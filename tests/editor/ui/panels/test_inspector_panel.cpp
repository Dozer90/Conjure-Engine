#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"
#include "prefab_reload_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/module_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/ui/script_attachment.h"
#include "editor/core/component_access.h"
#include "editor/core/prefab_view.h"
#include "conjure/editor/command_dispatcher.h"
#include "editor/core/property_help.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/typography.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/asset_parts.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/modules/module_manager.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// inspector_panel.h: the components of the primary selection through the property drawers in the kit's property grid
// (04b_editor_widget_kit.md 3.16.3, 3.16.5), the entity block and the Entity section above them with Advanced (editor
// UX round 2, items 12, 13 and 13a), and during play the pins (Alt + left click on a row, item 14) and "changed in
// play" dots of play-mode persist (04_editor.md 3.13), and the Persist panel's reveal (04b 3.16.11).

namespace inspector_test {

    struct band {
        conjure::f32 low = 0.0f;
        conjure::f32 high = 1.0f;
    };

    /// <summary>
    /// A component with a nested struct, a list of structs and a list of numbers, for the field paths of the pins.
    /// </summary>
    struct mixer {
        conjure::f32 volume = 1.0f;
        band tone = {};
        std::array<band, 2> stages = {};
        std::array<conjure::f32, 3> weights = {};
    };

    /// <summary>
    /// The type the test plugin's drawer draws (editor_test::UI_PLUGIN_DRAWER_TYPE).
    /// </summary>
    struct spline_settings {
        conjure::f32 tension = 0.5f;
    };

    /// <summary>
    /// A component with a colour and a value a module's drawer draws.
    /// </summary>
    struct lamp {
        conjure::math::vec3 colour = conjure::math::vec3(0.25f, 0.5f, 0.75f);
        spline_settings path = {};
    };

    /// <summary>
    /// The values an Inspector row remembers more of than the component holds.
    /// </summary>
    struct gauge_part {
        conjure::math::quat facing = conjure::math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        conjure::math::vec3 colour = conjure::math::vec3(0.5f);
        conjure::math::transform pose = {};
    };

    /// <summary>
    /// A component with a number of each kind a text can be typed in.
    /// </summary>
    struct gauge {
        conjure::f32 level = 0.0f;
        conjure::f32 turn = 0.0f;
        conjure::i32 steps = 0;
        conjure::u64 serial = 0;
        conjure::math::quat facing = conjure::math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        conjure::math::vec4 uvRect = conjure::math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        conjure::math::vec4 colour = conjure::math::vec4(1.0f);
        conjure::math::transform pose = {};
        gauge_part part = {};
        std::array<gauge_part, 2> parts = {};
    };
}

CONJURE_REFLECT_STRUCT(inspector_test::band, "test.inspector_band", CONJURE_FIELD(low), CONJURE_FIELD(high));
CONJURE_REFLECT_STRUCT(inspector_test::mixer, "test.inspector_mixer",
    CONJURE_FIELD(volume, .tooltip = "How loud the mixer is."),
    CONJURE_FIELD(tone),
    CONJURE_FIELD(stages),
    CONJURE_FIELD(weights));
CONJURE_COMPONENT(inspector_test::mixer, "test.inspector_mixer");
CONJURE_REFLECT_STRUCT(inspector_test::spline_settings, "test::spline_settings", CONJURE_FIELD(tension));
CONJURE_REFLECT_STRUCT(inspector_test::lamp, "test.inspector_lamp", CONJURE_FIELD(colour), CONJURE_FIELD(path));
CONJURE_COMPONENT(inspector_test::lamp, "test.inspector_lamp");
CONJURE_REFLECT_STRUCT(inspector_test::gauge_part, "test.inspector_gauge_part",
    CONJURE_FIELD(facing),
    CONJURE_FIELD(colour),
    CONJURE_FIELD(pose));
CONJURE_REFLECT_STRUCT(inspector_test::gauge, "test.inspector_gauge",
    CONJURE_FIELD(level),
    CONJURE_FIELD(turn, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(steps, .min = 0.0, .max = 10.0),
    CONJURE_FIELD(serial),
    CONJURE_FIELD(facing),
    CONJURE_FIELD(uvRect),
    CONJURE_FIELD(colour),
    CONJURE_FIELD(pose),
    CONJURE_FIELD(part),
    CONJURE_FIELD(parts));
CONJURE_COMPONENT(inspector_test::gauge, "test.inspector_gauge");

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::string_view TRANSFORM = "conjure.scene.local_transform";
    constexpr std::string_view NAME = "conjure.scene.name";
    constexpr std::string_view SPRITE = "conjure.renderer.sprite";
    constexpr std::string_view LAYER = "conjure.scene.layer";
    constexpr std::string_view ENTITY_SECTION = inspector_panel::ENTITY_SECTION_KEY;
    constexpr std::string_view MIXER = "test.inspector_mixer";
    constexpr std::string_view LAMP = "test.inspector_lamp";
    constexpr std::string_view GAUGE = "test.inspector_gauge";
    // intern() keeps the field name visible; a constant-initialised id is never interned.
    const std::array<ecs::dynamic_field_desc, 1> HEALTH_FIELDS = {
        ecs::dynamic_field_desc{core::string_id::intern("points"), core::reflect::type_id_of<f32>(), 0},
    };
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    constexpr std::string_view SCRIPT = "conjure.scripting.script_component";
#endif
    constexpr std::string_view POSITION_PATH = "conjure.scene.local_transform.position";

    /// <summary>
    /// The window the panel is drawn in: the mockup's inspector column, tall enough for every component the tests
    /// add.
    /// </summary>
    constexpr ImVec2 PANEL_SIZE = ImVec2(340.0f, 1800.0f);

    /// <summary>
    /// update() and one frame of the panel in a window pinned at the origin, in a kit frame of the test's ui_kit, as
    /// editor_layer brackets the workspace.
    /// </summary>
    void draw(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      ImVec2 size = PANEL_SIZE
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(size, ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    [[nodiscard]] math::vec2 display() noexcept {
        return math::vec2(PANEL_SIZE.x + 400.0f, PANEL_SIZE.y + 200.0f);
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    [[nodiscard]] std::string_view text_of(const kit::record_item &item) {
        return record().text_of(item);
    }

    /// <summary>
    /// The last frame's section of a key (its header), or nullptr.
    /// </summary>
    [[nodiscard]] const kit::record_item *section_of(std::string_view key) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::SECTION && record().key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The first item of a kind keyed 'key' in the section 'section' (after its header, before the next section's),
    /// or nullptr.
    /// </summary>
    [[nodiscard]] const kit::record_item *in_section(
      std::string_view section,
      kit::widget_kind kind,
      std::string_view key
    ) {
        bool inside = false;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::SECTION) {
                if (inside) {
                    return nullptr;
                }
                inside = record().key_of(item) == section;
                continue;
            }
            if (inside && item.kind == kind && record().key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The last frame's menu item of a key, or nullptr.
    /// </summary>
    [[nodiscard]] const kit::record_item *menu_item(std::string_view key) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::MENU_ITEM && record().key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const kit::record_item *row_in(std::string_view section, std::string_view row) {
        return in_section(section, kit::widget_kind::PROPERTY_ROW, row);
    }

    /// <summary>
    /// The nth item of a kind the last frame recorded inside 'area', or nullptr.
    /// </summary>
    [[nodiscard]] const kit::record_item *inside(kit::widget_kind kind, const kit::rect &area, usize nth = 0) {
        for (const kit::record_item &item : record().items()) {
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
    /// The status pin of a field's row (shown while anything in the row is pinned or the pointer is on the row), of a
    /// section's header, and the entity pin; 0 when not drawn.
    /// </summary>
    [[nodiscard]] u32 row_pin(std::string_view section, std::string_view row) {
        const kit::record_item *found = row_in(section, row);
        const kit::record_item *pin = found != nullptr ? inside(kit::widget_kind::PIN_TOGGLE, found->bounds) : nullptr;
        return pin != nullptr ? pin->id : 0;
    }

    [[nodiscard]] u32 header_pin(std::string_view section) {
        const kit::record_item *header = section_of(section);
        if (header == nullptr) {
            return 0;
        }
        const kit::record_item *pin = inside(kit::widget_kind::PIN_TOGGLE, header->bounds);
        return pin != nullptr ? pin->id : 0;
    }

    [[nodiscard]] u32 entity_pin() {
        const kit::record_item *button = record().find(inspector_panel::ENTITY_PIN_KEY);
        return button != nullptr ? button->id : 0;
    }

    /// <summary>
    /// The line token the fields of a row were drawn with (PERSIST for a persisted value).
    /// </summary>
    [[nodiscard]] kit::colour_token field_line(std::string_view section, std::string_view row) {
        const kit::record_item *found = row_in(section, row);
        REQUIRE(found != nullptr);
        const kit::record_item *field = inside(kit::widget_kind::NUMBER_FIELD, found->bounds);
        REQUIRE(field != nullptr);
        return field->line;
    }

    /// <summary>
    /// Clicks a widget by id (ImGui::ActivateItemByID) on the next frame, then draws one more so the activation ends.
    /// Nothing for id 0 (a widget that is not drawn) but the two frames.
    /// </summary>
    void activate(editor_test::headless_editor &editor, inspector_panel &panel, imgui_frame_scope &scope, u32 id) {
        if (id != 0) {
            ImGui::ActivateItemByID(id);
        }
        draw(editor, panel, scope);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// An Alt + left click at a point (editor UX round 2, item 14d: how a property is pinned or unpinned in play).
    /// </summary>
    void alt_click(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at
    ) {
        editor_ui_test::alt_click(at, [&]() { draw(editor, panel, scope); });
    }

    /// <summary>
    /// An Alt + left click on a row's label (its first line): pins or unpins the row's whole value.
    /// </summary>
    void alt_click_row(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      std::string_view section,
      std::string_view row
    ) {
        const kit::record_item *found = row_in(section, row);
        REQUIRE(found != nullptr);
        alt_click(editor, panel, scope, math::vec2(found->bounds.min.x + 40.0f, found->bounds.min.y + 11.0f));
    }

    /// <summary>
    /// The nth number field of a row (a vector's component k), REQUIREd to be drawn.
    /// </summary>
    [[nodiscard]] const kit::record_item &number_in(std::string_view section, std::string_view row, usize nth) {
        const kit::record_item *found = row_in(section, row);
        REQUIRE(found != nullptr);
        const kit::record_item *field = inside(kit::widget_kind::NUMBER_FIELD, found->bounds, nth);
        REQUIRE(field != nullptr);
        return *field;
    }

    /// <summary>
    /// A right click at a point: the pointer there for a frame, the right button down for one and up for one, then a
    /// frame for the menu it opens to appear.
    /// </summary>
    void right_click(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at
    ) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // The pointer leaves, so nothing stays hovered.
        io.AddMousePosEvent(-1000.0f, -1000.0f);
    }

    [[nodiscard]] math::vec2 centre_of(const kit::record_item &item) {
        return (item.bounds.min + item.bounds.max) * 0.5f;
    }

    /// <summary>
    /// Clicks the menu item of a label in the open menu, the way keyboard navigation does.
    /// </summary>
    void click_menu_item(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      std::string_view label
    ) {
        const kit::record_item *item = record().find(label);
        REQUIRE(item != nullptr);
        REQUIRE(item->kind == kit::widget_kind::MENU_ITEM);
        activate(editor, panel, scope, item->id);
    }

    /// <summary>Expand every group so a collapsed group cannot hide an unwanted row from a test.</summary>
    void expand_component_groups(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope
    ) {
        std::vector<std::string> groups = {};
        for (const auto &row : record().items()) {
            if (row.kind == kit::widget_kind::MENU_ITEM) {
                CHECK(row.role == kit::type_role::HEADING);
                groups.emplace_back(record().key_of(row));
            }
        }
        REQUIRE_FALSE(groups.empty());
        CHECK(std::ranges::is_sorted(groups));
        for (const auto &group : groups) {
            click_menu_item(editor, panel, scope, group);
        }
        draw(editor, panel, scope);
    }

    void check_section_menu(bool script) {
        std::vector<std::string> order = {};
        for (const auto &row : record().items()) {
            if (row.kind == kit::widget_kind::MENU_ITEM) {
                order.emplace_back(text_of(row));
            } else if (!order.empty() && order.back() != "Remove" && row.kind == kit::widget_kind::SEPARATOR) {
                order.emplace_back("|");
            }
        }
        std::vector<std::string> expected = {};
        if (script) {
            expected = {"Open Script", "Open in Explorer"};
        }
        expected.insert(expected.end(), {
          "Copy Component Values", "Paste Component Values", "Paste Component Values as New", "|",
          "Copy as JSON", "|", "Remove",
        });
        CHECK(order == expected);
        const auto &remove = CONJURE_REQUIRE_NOT_NULL(menu_item(inspector_panel::REMOVE_ITEM));
        CHECK(remove.text == kit::colours_of(kit::tone::ERR).text);
    }

    void select(editor_test::headless_editor &editor, const std::string &guid) {
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
    }

    [[nodiscard]] core::uuid uuid_of(const std::string &guid) {
        return core::uuid::parse(guid).value_or(core::uuid::null());
    }

    /// <summary>
    /// Two objects in the order in which an edit of both visits them: by guid, and a new guid is random.
    /// </summary>
    [[nodiscard]] std::array<std::string, 2> create_pair(editor_test::headless_editor &editor) {
        std::array<std::string, 2> pair = {editor.create_entity("First"), editor.create_entity("Second")};
        std::ranges::sort(pair, {}, uuid_of);
        return pair;
    }

    [[nodiscard]] std::span<const persist_entry> pins(editor_test::headless_editor &editor) {
        return editor.context().play().persisted().entries();
    }

    void register_mixer(editor_test::headless_editor &editor) {
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<inspector_test::mixer>());
    }

    /// <summary>
    /// An entity with a lamp, selected.
    /// </summary>
    [[nodiscard]] std::string select_lamp(editor_test::headless_editor &editor) {
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<inspector_test::lamp>());
        const std::string guid = editor.create_entity("Lamp");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", LAMP}}));
        select(editor, guid);
        return guid;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Makes a script class with integer fields known to the runtime, so play mode runs live instances of it.
    /// </summary>
    void register_script_class(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::initializer_list<std::string_view> fields
    ) {
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_info type = {};
        type.fullName = std::string(name);
        type.hash = scripting::script_name_hash(name);
        for (const std::string_view field : fields) {
            scripting::script_field_info info = {};
            info.name = std::string(field);
            info.hash = scripting::script_name_hash(field);
            info.kind = scripting::script_field_kind::INT32;
            info.defaultValue = core::json::document::parse("0").value();
            type.fields.push_back(std::move(info));
        }
        type.sort_fields();
        scripting::script_class_registry &classes = runtime->classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();
    }

    /// <summary>
    /// A field of a script class as its code declares it: 'code' is the default's JSON, "" for a class whose
    /// constructor failed (no default known).
    /// </summary>
    struct declared_field {
        std::string_view name = {};
        scripting::script_field_kind kind = scripting::script_field_kind::INT32;
        std::string_view code = "0";
        bool hidden = false;                    // [HideInInspector]
        scripting::script_field_kind element = scripting::script_field_kind::INT32;     // LIST only
        std::string_view assetType = {};        // an AssetRef's type, or that of a list of them
    };

    [[nodiscard]] scripting::script_class_info declared_class(
      std::string_view name,
      std::initializer_list<declared_field> fields
    ) {
        scripting::script_class_info type = {};
        type.fullName = std::string(name);
        type.hash = scripting::script_name_hash(name);
        for (const declared_field &field : fields) {
            scripting::script_field_info info = {};
            info.name = std::string(field.name);
            info.hash = scripting::script_name_hash(field.name);
            info.kind = field.kind;
            info.elementKind = field.element;
            info.defaultValue = core::json::document::parse(field.code.empty() ? "null" : field.code).value();
            if (field.hidden) {
                info.meta = core::json::object({{"hidden", true}});
            }
            if (!field.assetType.empty()) {
                info.meta = core::json::object({{"assetType", field.assetType}});
            }
            type.fields.push_back(std::move(info));
        }
        return type;
    }

    /// <summary>
    /// Makes these script classes, and only these, the loaded build's, as compiling the scripts does.
    /// </summary>
    void load_script_classes(
      editor_test::headless_editor &editor,
      std::initializer_list<scripting::script_class_info> types
    ) {
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_registry &classes = runtime->classes_mutable();
        classes.begin_staging();
        for (const scripting::script_class_info &type : types) {
            CONJURE_REQUIRE_OK(classes.stage_class(type));
        }
        classes.commit_staging();
    }

    /// <summary>
    /// The fields the entity's nth script holds itself, as component.get answers them.
    /// </summary>
    [[nodiscard]] core::json::document own_fields(
      editor_test::headless_editor &editor,
      const std::string &guid,
      usize index = 0
    ) {
        const core::json::document got =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        return core::json::document::from_value(got.root()["value"]["scripts"][index]["fields"]);
    }

    /// <summary>
    /// The names of the rows a script's section lists, in their order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> script_row_names(std::string_view section) {
        std::vector<std::string> names = {};
        bool within = false;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::SECTION) {
                within = record().key_of(item) == section;
            } else if (within && item.kind == kit::widget_kind::PROPERTY_ROW) {
                const std::string_view key = record().key_of(item);
                names.emplace_back(key.substr(key.rfind('/') + 1));
            }
        }
        return names;
    }

    /// <summary>
    /// True when the last frame drew this text as a label.
    /// </summary>
    [[nodiscard]] bool label_shown(std::string_view text) {
        return std::ranges::any_of(record().items(), [text](const kit::record_item &item) {
            return item.kind == kit::widget_kind::LABEL && text_of(item) == text;
        });
    }
#endif

    void move_to(editor_test::headless_editor &editor, const std::string &guid, f32 x, f32 y, f32 z) {
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", guid}, {"position", core::json::array({x, y, z})}})
        );
    }

    [[nodiscard]] core::json::document position_of(editor_test::headless_editor &editor, const std::string &guid) {
        const core::json::document got =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        return core::json::document::from_value(got.root()["value"]);
    }

    [[nodiscard]] bool has_component(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view component
    ) {
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        return info.root()["components"].contains(component);
    }

    /// <summary>
    /// Types text into a field by id: activated for text input, the characters, then Enter; a frame each.
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      u32 id,
      const char *text
    ) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        kit_test::type_text(text);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// Drags a number field by 60 px in three steps, a frame each, from the press to the frame after the release. The
    /// press is 'offset' px right of its middle: a second one at the same place would be a double click.
    /// </summary>
    void drag_number(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      const kit::record_item &field,
      f32 offset = 0.0f
    ) {
        const math::vec2 from = centre_of(field) + math::vec2(offset, 0.0f);
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(from.x, from.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        for (const f32 moved : {20.0f, 40.0f, 60.0f}) {
            io.AddMousePosEvent(from.x + moved, from.y);
            draw(editor, panel, scope);
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        io.AddMousePosEvent(-1000.0f, -1000.0f);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this context (installed per test), and how often it was read.
    /// </summary>
    std::string gClipboard = {};
    int gClipboardReads = 0;

    void capture_clipboard() {
        gClipboard.clear();
        gClipboardReads = 0;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            gClipboard = text != nullptr ? text : "";
        };
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext *) {
            ++gClipboardReads;
            return gClipboard.c_str();
        };
    }

    /// <summary>
    /// What the clipboard holds as JSON (null for a text that is none).
    /// </summary>
    [[nodiscard]] core::json::document clipboard_json() {
        core::result<core::json::document> parsed = core::json::document::parse(gClipboard);
        return parsed.has_value() ? std::move(parsed).value() : core::json::document{};
    }

    /// <summary>
    /// A click with Shift held at a point: the pointer there and Shift down for a frame, the button down for one and
    /// up for one, then Shift up and the pointer away.
    /// </summary>
    void shift_click(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &at,
      ImGuiMouseButton button
    ) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        kit_test::key(ImGuiMod_Shift, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(button, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(button, false);
        draw(editor, panel, scope);
        kit_test::key(ImGuiMod_Shift, false);
        io.AddMousePosEvent(-1000.0f, -1000.0f);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// The label of a row or a group, where its menu opens and no value is.
    /// </summary>
    [[nodiscard]] math::vec2 label_at(std::string_view section, kit::widget_kind kind, std::string_view key) {
        const kit::record_item *item = in_section(section, kind, key);
        REQUIRE_MESSAGE(item != nullptr, key);
        return math::vec2(item->bounds.min.x + 60.0f, item->bounds.min.y + 11.0f);
    }

    /// <summary>
    /// Opens a field's menu with a right click on its label.
    /// </summary>
    void open_field_menu(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      std::string_view section,
      kit::widget_kind kind,
      std::string_view key
    ) {
        right_click(editor, panel, scope, label_at(section, kind, key));
        REQUIRE_MESSAGE(menu_item(COPY_FIELD_NAME_ITEM) != nullptr, key);
    }

    void open_form_menu(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      std::string_view title
    ) {
        const auto &item = CONJURE_REQUIRE_NOT_NULL(record().find(title));
        REQUIRE(item.kind == kit::widget_kind::MENU);
        activate(editor, panel, scope, item.id);
    }

    void close_menu(editor_test::headless_editor &editor, inspector_panel &panel, imgui_frame_scope &scope) {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// Whether an entry of the open menu can be chosen.
    /// </summary>
    [[nodiscard]] bool can_choose(std::string_view label) {
        const kit::record_item *item = menu_item(label);
        REQUIRE_MESSAGE(item != nullptr, label);
        return !item->has(kit::item_state_flags::DISABLED);
    }

    /// <summary>
    /// A value by its property path, as component.get answers it.
    /// </summary>
    [[nodiscard]] core::json::document value_of(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view path
    ) {
        const core::json::document got =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", path}}));
        return core::json::document::from_value(got.root()["value"]);
    }

    /// <summary>
    /// The content window the panel's body scrolls in.
    /// </summary>
    [[nodiscard]] const ImGuiWindow *content_window();

    /// <summary>
    /// The characters of a number drawn inside 'area' of the panel's content, read from the glyphs of its draw list;
    /// '?' for a glyph a number has not, such as the ellipsis of a cut one.
    /// </summary>
    [[nodiscard]] std::string drawn_number(ImFont &font, const kit::rect &area) {
        const ImVector<ImDrawVert> &vertices = kit_test::window_draw_list(content_window()).VtxBuffer;
        const ImVec2 blank = ImGui::GetIO().Fonts->TexUvWhitePixel;
        std::string drawn = {};
        for (int index = 0; index + 3 < vertices.Size; ++index) {
            const ImDrawVert &corner = vertices[index];
            const ImDrawVert &right = vertices[index + 1];
            const ImDrawVert &opposite = vertices[index + 2];
            // ImGui writes a glyph as a quad, clockwise from its top left corner.
            const bool quad = corner.pos.y == right.pos.y && right.pos.x == opposite.pos.x &&
              right.pos.x > corner.pos.x && opposite.pos.y > corner.pos.y && opposite.uv.x > corner.uv.x &&
              opposite.uv.y > corner.uv.y && corner.uv.x != blank.x;
            if (!quad || !area.contains(math::vec2(corner.pos.x, corner.pos.y))) {
                continue;
            }
            char found = '?';
            for (const char character : std::string_view("-.0123456789")) {
                const ImFontGlyph *glyph = font.FindGlyphNoFallback(static_cast<ImWchar>(character));
                if (glyph != nullptr && glyph->U0 == corner.uv.x && glyph->V0 == corner.uv.y) {
                    found = character;
                }
            }
            drawn += found;
            index += 3;
        }
        return drawn;
    }

    [[nodiscard]] const ImGuiWindow *content_window() {
        const ImGuiWindow *found = editor_test::find_window_containing("Inspector/##panel_content");
        REQUIRE(found != nullptr);
        return found;
    }

    /// <summary>
    /// A text typed into the number 'number' of a row (a vector's component).
    /// </summary>
    struct typed_step {
        usize number = 0;
        const char *text = "";
    };

    [[nodiscard]] std::string gauge_path(std::string_view field) {
        return std::format("{}.{}", GAUGE, field);
    }

    /// <summary>
    /// An entity per value (JSON), each with a gauge whose 'field' holds it.
    /// </summary>
    [[nodiscard]] std::vector<std::string> make_gauges(
      editor_test::headless_editor &editor,
      std::string_view field,
      std::span<const std::string> values
    ) {
        std::vector<std::string> made = {};
        for (const std::string &value : values) {
            const std::string guid = editor.create_entity("Gauge");
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", GAUGE}}));
            const core::result<core::json::document> parsed = core::json::document::parse(value);
            CONJURE_REQUIRE_OK(parsed);
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", gauge_path(field)}, {"value", parsed.value()},
            }));
            made.push_back(guid);
        }
        return made;
    }

    void register_gauge(editor_test::headless_editor &editor) {
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<inspector_test::gauge>());
    }

    /// <summary>
    /// Selects these entities together, the last of them the primary.
    /// </summary>
    void select_all(editor_test::headless_editor &editor, std::span<const std::string> guids) {
        core::json::document entities = core::json::document::array();
        for (const std::string &guid : guids) {
            entities.push_back(std::string_view(guid));
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", entities}}));
    }

    /// <summary>
    /// The rule a typed number follows: the same texts typed once for gauges selected together, and once for each of
    /// their like selected alone, leave the same values.
    /// </summary>
    void check_typed_alike(
      editor_test::headless_editor &editor,
      std::string_view field,
      const std::vector<std::string> &values,
      std::initializer_list<typed_step> steps
    ) {
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const std::string row = std::format("/{}", field);
        const std::vector<std::string> together = make_gauges(editor, field, values);
        const std::vector<std::string> alone = make_gauges(editor, field, values);
        const auto type = [&] {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            for (const typed_step &step : steps) {
                type_into(editor, panel, scope, number_in(GAUGE, row, step.number).id, step.text);
            }
        };
        select_all(editor, together);
        type();
        for (usize index = 0; index < alone.size(); ++index) {
            select(editor, alone[index]);
            type();
            CAPTURE(values[index]);
            const core::json::document expected = value_of(editor, alone[index], gauge_path(field));
            const core::json::document got = value_of(editor, together[index], gauge_path(field));
            CAPTURE(core::json::to_string(expected.root()));
            CAPTURE(core::json::to_string(got.root()));
            CHECK(same_json_value(got.root(), expected.root()));
            CHECK_FALSE(same_json_value(got.root(), core::json::document::parse(values[index]).value().root()));
        }
    }

    /// <summary>
    /// A rotation of these angles in degrees, as a component holds it.
    /// </summary>
    [[nodiscard]] std::string rotation_text(f32 x, f32 y, f32 z) {
        const math::quat rotation = glm::normalize(math::quat(glm::radians(math::vec3(x, y, z))));
        return std::format("[{},{},{},{}]", rotation.x, rotation.y, rotation.z, rotation.w);
    }

    /// <summary>
    /// A transform inside a component, with this position (JSON) and rotation (rotation_text).
    /// </summary>
    [[nodiscard]] std::string pose_text(std::string_view position, std::string_view rotation) {
        return std::format(R"({{"position":{},"rotation":{},"scale":[1,2,3]}})", position, rotation);
    }

    /// <summary>
    /// Sets a value of one gauge from outside the Inspector.
    /// </summary>
    void set_gauge(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view field,
      const core::json::document &value
    ) {
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", gauge_path(field)}, {"value", value},
        }));
    }

    /// <summary>
    /// The rotation a gauge's 'field' holds.
    /// </summary>
    [[nodiscard]] math::quat rotation_of(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view field
    ) {
        const core::json::document stored = value_of(editor, guid, gauge_path(field));
        std::array<f32, 4> parts = {};
        for (usize index = 0; index < parts.size(); ++index) {
            parts[index] = stored.root()[index].as_f32();
        }
        return math::quat(parts[3], parts[0], parts[1], parts[2]);
    }

    /// <summary>
    /// Whether a rotation is the one of these angles in degrees, with none about Z.
    /// </summary>
    [[nodiscard]] bool turned_to(const math::quat &rotation, f32 x, f32 y) {
        return math::same_rotation(rotation, math::quat(glm::radians(math::vec3(x, y, 0.0f))), 1.0e-5f);
    }

    /// <summary>
    /// Checks the red, green and blue of a gauge's 'field'.
    /// </summary>
    void check_colour(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view field,
      const math::vec3 &expected
    ) {
        const core::json::document colour = value_of(editor, guid, gauge_path(field));
        CAPTURE(core::json::to_string(colour.root()));
        CHECK(colour.root()[0].as_f32() == doctest::Approx(expected.x));
        CHECK(colour.root()[1].as_f32() == doctest::Approx(expected.y));
        CHECK(colour.root()[2].as_f32() == doctest::Approx(expected.z));
    }

    /// <summary>
    /// Chooses the form a gauge's row shows its value in, from the row's menu.
    /// </summary>
    void show_as(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      std::string_view row,
      std::string_view form
    ) {
        open_field_menu(editor, panel, scope, GAUGE, kit::widget_kind::PROPERTY_ROW, row);
        open_form_menu(editor, panel, scope, "Show As");
        click_menu_item(editor, panel, scope, form);
        draw(editor, panel, scope);
    }

    /// <summary>
    /// The text the edit of a number starts from: the dash where the selected objects differ in it.
    /// </summary>
    [[nodiscard]] std::string edit_start(
      editor_test::headless_editor &editor,
      inspector_panel &panel,
      imgui_frame_scope &scope,
      u32 id
    ) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        std::string text(kit::current()->edits().buffer());
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw(editor, panel, scope);
        return text;
    }
}

TEST_SUITE("editor/ui/panels/inspector_panel") {
    namespace {
        constexpr std::string_view COPY_VALUES = "Copy Component Values";
        constexpr std::string_view PASTE_VALUES = "Paste Component Values";
        constexpr std::string_view PASTE_NEW = "Paste Component Values as New";

        struct component_menu_rig {
            editor_test::headless_editor editor = {};
            property_drawer_registry drawers = {};
            inspector_panel panel{drawers};
            imgui_frame_scope scope{display()};
            editor_test::ui_kit uiKit{};

            component_menu_rig() {
                capture_clipboard();
            }

            void refresh() {
                draw(editor, panel, scope);
                draw(editor, panel, scope);
            }

            void inspect(const std::string &guid) {
                select(editor, guid);
                refresh();
            }

            void both(const std::string &one, const std::string &two) {
                (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({one, two})}}));
                refresh();
            }

            void menu(std::string_view section) {
                const auto &header = CONJURE_REQUIRE_NOT_NULL(section_of(section));
                right_click(editor, panel, scope, centre_of(header));
            }

            void settings() {
                const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::SETTINGS_KEY));
                activate(editor, panel, scope, button.id);
                refresh();
            }

            void choose(std::string_view command) {
                REQUIRE(can_choose(command));
                click_menu_item(editor, panel, scope, command);
                refresh();
            }
        };
    }

    TEST_CASE("inspector_panel - disabled nested actions explain how to change the copy or its source") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        auto &context = editor.context();
        const auto create = [&](const char *name) {
            const auto root = editor.create_entity(name);
            const auto made = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", name}}));
            return core::uuid::parse(made.root()["uuid"].as_string()).value();
        };
        const auto wheel = create("Wheel");
        const auto car = create("Car");
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const prefab_target target(context, view.address());
        REQUIRE(static_cast<bool>(target));
        const auto made = context.dispatcher().execute({"prefab.instantiate", core::json::object({
          {"prefab", wheel.to_string()}
        })});
        CONJURE_REQUIRE_OK(made);
        const auto guid = core::uuid::parse(made->root()["guids"][0].as_string()).value();
        view.selection.set(std::array{guid});
        view.selection.rebuild(view.scene);
        rig.refresh();
        const auto check = [&](std::string_view key, std::string_view reason) {
            const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            CHECK(button.has(kit::item_state_flags::DISABLED));
            rig.scope.set_mouse(button.bounds.centre(), false);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, rig.panel, rig.scope);
            }
            CHECK(std::ranges::any_of(record().items(), [&](const auto &row) { return text_of(row) == reason; }));
        };
        check(inspector_panel::REVERT_PREFAB_KEY, "Return to the scene to revert this copy.");
        check(inspector_panel::APPLY_PREFAB_KEY, "Open this prefab to edit it.");
    }

    TEST_CASE("inspector_panel - paste component values and copy JSON in a source leave the level alone") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        auto &context = editor.context();
        const auto root = editor.create_entity("Door");
        const auto source = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "Door"}}));
        const auto other = editor.create_entity("Marker");
        move_to(editor, other, 7, 2, 3);
        rig.inspect(other);
        rig.menu(TRANSFORM);
        rig.choose(COPY_VALUES);
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(core::uuid::parse(source.root()["uuid"].as_string()).value()));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        {
            const prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            rig.refresh();
            rig.menu(TRANSFORM);
            rig.choose(PASTE_VALUES);
            CHECK(view.scene.local_transform_of(view.root)->position == math::vec3(7, 2, 3));
            rig.menu(TRANSFORM);
            rig.choose(inspector_panel::COPY_JSON_ITEM);
            CHECK(clipboard_json().root()["position"][0].as_f32() == 7.0f);
        }
        CHECK(view.history.size() == 1);
        CHECK(context.undo().size() == steps);
        CHECK(context.selection().primary().to_string() == other);
        const auto original = context.scene().find_guid(core::uuid::parse(root).value());
        CHECK(context.scene().local_transform_of(original)->position == math::vec3(0.0f));
    }

    TEST_CASE("inspector_panel - component values use one clipboard snapshot and the local Transform") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto parent = editor.create_entity("Parent");
        move_to(editor, parent, 80, 0, 0);
        const auto source = editor.create_entity("Child", parent);
        const auto other = editor.create_entity("Root");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", source}, {"position", core::json::array({3, 4, 5})},
          {"rotation", core::json::array({0, 0, 1, 0})}, {"scale", core::json::array({2, 3, 4})},
        }));
        rig.inspect(source);
        rig.menu(TRANSFORM);
        rig.choose(COPY_VALUES);
        CHECK(clipboard_json().root()["type"].as_string() == TRANSFORM);
        const auto expected = value_of(editor, source, TRANSFORM);
        rig.inspect(other);
        const auto original = value_of(editor, other, TRANSFORM);
        const auto cursor = editor.context().undo().cursor();
        gClipboardReads = 0;
        rig.menu(TRANSFORM);
        CHECK_FALSE(can_choose(PASTE_NEW));
        CHECK(gClipboardReads == 1);
        gClipboard = "changed in another program";
        rig.refresh();
        rig.choose(PASTE_VALUES);
        CHECK(gClipboardReads == 1);
        CHECK(value_of(editor, other, TRANSFORM) == expected);
        CHECK(editor.context().undo().cursor() == cursor + 1);
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, other, TRANSFORM) == original);
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, other, TRANSFORM) == expected);
    }

    TEST_CASE("inspector_panel - broken and untyped clipboard text stays silent and cannot paste") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto target = editor.create_entity("Target");
        rig.inspect(target);
        SUBCASE("truncated") {
            gClipboard = "{\"conjureComponentValues\":";
        }
        SUBCASE("foreign") {
            gClipboard = R"({"type":"conjure.scene.local_transform","value":{}})";
        }
        SUBCASE("unsupported version") {
            gClipboard = R"({"conjureComponentValues":2,"type":"conjure.scene.local_transform",)"
              R"("enabled":true,"value":{"position":[9,9,9]}})";
        }
        SUBCASE("unmarked Transform") {
            rig.menu(TRANSFORM);
            rig.choose(inspector_panel::COPY_JSON_ITEM);
        }
        const auto revision = editor.context().revision();
        const testing::log_capture logs;
        rig.menu(TRANSFORM);
        rig.refresh();
        CHECK_FALSE(can_choose(PASTE_VALUES));
        CHECK_FALSE(can_choose(PASTE_NEW));
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE("inspector_panel - Paste as New skips owners and adds one component across the selection") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto first = select_lamp(editor);
        const auto second = editor.create_entity("Empty");
        rig.inspect(first);
        rig.menu(LAMP);
        rig.choose(COPY_VALUES);
        rig.both(first, second);
        rig.menu(TRANSFORM);
        CHECK_FALSE(can_choose(COPY_VALUES));
        CHECK_FALSE(can_choose(PASTE_VALUES));
        const auto cursor = editor.context().undo().cursor();
        const testing::log_capture logs;
        {
            const editor_test::info_log_scope infoLines = {};
            rig.choose(PASTE_NEW);
        }
        CHECK(logs.contains(core::log_level::INFO, "skipped 1 object"));
        CHECK(value_of(editor, second, LAMP) == value_of(editor, first, LAMP));
        CHECK(editor.context().undo().cursor() == cursor + 1);
        (void) editor.ok("history.undo");
        CHECK(has_component(editor, first, LAMP));
        CHECK_FALSE(has_component(editor, second, LAMP));
        (void) editor.ok("history.redo");
        rig.refresh();
        rig.settings();
        CHECK_FALSE(can_choose(PASTE_NEW));
    }

    TEST_CASE("inspector_panel - Paste as New retains known members beside retired fields") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        register_mixer(editor);
        const auto [source, target] = create_pair(editor);
        (void) editor.ok("component.add", core::json::object({{"entity", source}, {"type", MIXER}}));
        rig.inspect(source);
        rig.menu(MIXER);
        rig.choose(COPY_VALUES);
        auto text = clipboard_json();
        auto sourceValues = core::json::document::from_value(text.root()["value"]);
        sourceValues.set("retired", 5);
        sourceValues.set("tone", core::json::object({{"low", 0.25f}, {"high", 0.75f}, {"old", 8}}));
        text.set("value", sourceValues);
        gClipboard = text.to_string();
        rig.inspect(target);
        const testing::log_capture logs;
        rig.settings();
        CHECK_FALSE(logs.contains("Paste skipped fields"));
        rig.choose(PASTE_NEW);
        const auto mixer = value_of(editor, target, MIXER);
        CHECK(mixer.root()["tone"]["low"].as_f32() == doctest::Approx(0.25f));
        CHECK(mixer.root()["tone"]["high"].as_f32() == doctest::Approx(0.75f));
        CHECK(logs.contains(core::log_level::WARN, "Paste skipped fields no longer present: retired, tone.old"));
    }

    TEST_CASE("inspector_panel - pasting shared component values is atomic even when Undo refuses") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto [left, right] = create_pair(editor);
        const auto source = editor.create_entity("Source");
        move_to(editor, source, 7, 0, 0);
        move_to(editor, left, 1, 0, 0);
        move_to(editor, right, 2, 0, 0);
        rig.inspect(source);
        rig.menu(TRANSFORM);
        rig.choose(COPY_VALUES);
        rig.both(left, right);
        bool refuse = false;
        SUBCASE("both fit") {}
        SUBCASE("no room for the step") {
            editor.context().undo().set_size_limit(1);
            refuse = true;
        }
        const auto cursor = editor.context().undo().cursor();
        rig.menu(TRANSFORM);
        rig.choose(PASTE_VALUES);
        if (!refuse) {
            CHECK(position_of(editor, left).root()[0].as_f32() == doctest::Approx(7.0f));
            CHECK(position_of(editor, right).root()[0].as_f32() == doctest::Approx(7.0f));
            CHECK(editor.context().undo().cursor() == cursor + 1);
            (void) editor.ok("history.undo");
        }
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(position_of(editor, left).root()[0].as_f32() == doctest::Approx(1.0f));
        CHECK(position_of(editor, right).root()[0].as_f32() == doctest::Approx(2.0f));
    }

    TEST_CASE("inspector_panel - Stop keeps only the pinned part of a pasted Transform") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto source = editor.create_entity("Source");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", source}, {"position", core::json::array({3, 0, 0})}, {"scale", core::json::array({4, 4, 4})},
        }));
        rig.inspect(source);
        rig.menu(TRANSFORM);
        rig.choose(COPY_VALUES);
        rig.inspect(target);
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", target}, {"path", "transform.position"}}));
        rig.refresh();
        rig.menu(TRANSFORM);
        rig.choose(PASTE_VALUES);
        CHECK(value_of(editor, target, "transform.scale").root()[0].as_f32() == doctest::Approx(4.0f));
        (void) editor.ok("play.stop");
        CHECK(position_of(editor, target).root()[0].as_f32() == doctest::Approx(3.0f));
        CHECK(value_of(editor, target, "transform.scale").root()[0].as_f32() == doctest::Approx(1.0f));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    constexpr std::string_view SCRIPT_SECTION = "conjure.scripting.script_component[0]";
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        constexpr std::string_view POSE = "conjure.renderer.sprite_animation";

        struct sprite_rig {
            editor_test::headless_editor editor = {};
            property_drawer_registry drawers = {};
            inspector_panel panel{drawers};
            imgui_frame_scope scope{display()};
            editor_test::ui_kit uiKit{};
            std::vector<assets::asset_handle> loaded = {};

            void show() {
                draw(editor, panel, scope);
                draw(editor, panel, scope);
            }

            void inspect(const std::string &object) {
                select(editor, object);
                show();
            }

            std::string sheet(std::string_view path = "Fox.png", std::string_view other = "Leap") {
                core::image image(2, 2);
                image.set_pixel(1, 0, core::rgba8{255, 255, 255, 255});
                const auto png = image.encode_png();
                CONJURE_REQUIRE_OK(png);
                CONJURE_REQUIRE_OK(editor.context().filesystem().write_file(
                  std::format("assets://{}", path), png.value()
                ));
                const auto still = core::json::object({{"name", "Rest"}, {"first", 1}, {"last", 1}});
                const auto run = core::json::object({{"name", other}, {"first", 1}, {"last", 2}});
                const auto cut = core::json::object({
                  {"x", 2}, {"names", core::json::array({"Stand", other})}, {"clips", core::json::array({still, run})},
                });
                const auto imported = editor.ok("asset.import", core::json::object({
                  {"source", path}, {"options", core::json::object({{"spriteSheet", cut}})},
                }));
                const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
                REQUIRE(id.has_value());
                auto handle = CONJURE_REQUIRE_NOT_NULL(editor.context().assets()).load_blocking(
                  *id, assets::blocking_load_warning::EXPECTED
                );
                CONJURE_REQUIRE_OK(handle);
                loaded.push_back(std::move(handle).value());
                return id->to_string();
            }

            std::string add(std::string_view texture, std::string_view clip = {}) {
                const auto object = editor.create_entity("Runner");
                (void) editor.ok("component.add", core::json::object({
                  {"entity", object}, {"type", "sprite"}, {"value", core::json::object({{"texture", texture}})},
                }));
                if (!clip.empty()) {
                    (void) editor.ok("component.add", core::json::object({
                      {"entity", object}, {"type", "sprite_animation"},
                      {"value", core::json::object({
                        {"clip", clip}, {"frame", "Stand"}, {"speed", 2}, {"loop", false},
                      })},
                    }));
                }
                return object;
            }

            void tick(std::string_view key = "/animated") {
                const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SPRITE, key));
                const auto &box = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::CHECKBOX, row.bounds));
                activate(editor, panel, scope, box.id);
            }

            void open_choices(std::string_view key) {
                const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SPRITE, key));
                const auto &button = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::DROPDOWN, row.bounds));
                activate(editor, panel, scope, button.id);
            }

            [[nodiscard]] u32 choice(std::string_view name) const {
                for (const auto &item : record().items()) {
                    if (item.kind == kit::widget_kind::MENU_ITEM && text_of(item) == name) {
                        return item.id;
                    }
                }
                return 0;
            }

            void choose(std::string_view key, std::string_view name) {
                open_choices(key);
                const auto id = choice(name);
                REQUIRE(id != 0);
                activate(editor, panel, scope, id);
            }

            void action(std::string_view key, std::string_view item) {
                open_field_menu(editor, panel, scope, SPRITE, kit::widget_kind::PROPERTY_ROW, key);
                REQUIRE(can_choose(item));
                click_menu_item(editor, panel, scope, item);
            }

            std::string clip(const std::string &guid) {
                return std::string(value_of(editor, guid, "sprite_animation.clip").root().as_string());
            }
        };
    }

    TEST_CASE("inspector_panel - Paste Component Values transfers both Sprite parts and their switches") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        capture_clipboard();
        const auto texture = rig.sheet();
        const auto source = rig.add(texture, "Leap");
        const auto target = rig.add(texture);
        for (const auto type : {SPRITE, POSE}) {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", source}, {"type", type}, {"enabled", false},
            }));
        }
        rig.inspect(source);
        right_click(editor, rig.panel, rig.scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        SUBCASE("marked") {
            click_menu_item(editor, rig.panel, rig.scope, COPY_VALUES);
        }
        SUBCASE("pair from Copy as JSON") {
            click_menu_item(editor, rig.panel, rig.scope, inspector_panel::COPY_JSON_ITEM);
        }
        rig.inspect(target);
        const auto cursor = editor.context().undo().cursor();
        right_click(editor, rig.panel, rig.scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        REQUIRE(can_choose(PASTE_VALUES));
        click_menu_item(editor, rig.panel, rig.scope, PASTE_VALUES);
        const auto enabled = [&](std::string_view type) {
            const auto id = editor.context().components().find(core::string_id(type));
            return editor.scene().world().is_component_enabled(editor.scene().find_guid(uuid_of(target)), id);
        };
        CHECK_FALSE(enabled(SPRITE));
        CHECK_FALSE(enabled(POSE));
        CHECK(value_of(editor, target, POSE) == value_of(editor, source, POSE));
        CHECK(editor.context().undo().cursor() == cursor + 1);
        (void) editor.ok("history.undo");
        CHECK(enabled(SPRITE));
        CHECK_FALSE(has_component(editor, target, POSE));
        (void) editor.ok("history.redo");
        CHECK(rig.clip(target) == "Leap");
    }

    TEST_CASE("inspector_panel - a pasted still clears only Clip and remembers it on the Sprite") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        capture_clipboard();
        const auto texture = rig.sheet();
        const auto still = rig.add(texture);
        const auto running = rig.add(texture, "Leap");
        rig.inspect(still);
        right_click(editor, rig.panel, rig.scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        click_menu_item(editor, rig.panel, rig.scope, COPY_VALUES);
        rig.inspect(running);
        right_click(editor, rig.panel, rig.scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        click_menu_item(editor, rig.panel, rig.scope, PASTE_VALUES);
        const auto data = value_of(editor, running, POSE);
        CHECK(rig.clip(running) == core::string_id{}.to_string());
        CHECK(data.root()["speed"].as_f32() == doctest::Approx(2.0f));
        CHECK_FALSE(data.root()["loop"].as_bool(true));
        CHECK(data.root()["frame"].as_string() == "Stand");
        rig.show();
        rig.tick();
        CHECK(rig.clip(running) == "Leap");
    }

    TEST_CASE("inspector_panel - adding Sprite values on a prefab keeps the asset link and can be reverted") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        capture_clipboard();
        const auto source = rig.add(rig.sheet(), "Leap");
        const auto target = editor.create_entity("Fox");
        (void) editor.ok("prefab.create", core::json::object({{"entity", target}, {"path", "prefabs/fox"}}));
        rig.inspect(source);
        right_click(editor, rig.panel, rig.scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        click_menu_item(editor, rig.panel, rig.scope, COPY_VALUES);
        rig.inspect(target);
        const auto &settings = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::SETTINGS_KEY));
        activate(editor, rig.panel, rig.scope, settings.id);
        click_menu_item(editor, rig.panel, rig.scope, PASTE_NEW);
        CHECK(rig.clip(target) == "Leap");
        rig.show();
        const auto &revert = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REVERT_PREFAB_KEY));
        activate(editor, rig.panel, rig.scope, revert.id);
        CHECK_FALSE(has_component(editor, target, SPRITE));
        CHECK_FALSE(has_component(editor, target, POSE));
    }

    TEST_CASE("inspector_panel - paste names a missing Sprite texture once and retains its guid") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto [source, target] = create_pair(editor);
        const auto missing = editor.create_entity("Not an asset");
        (void) editor.ok("component.add", core::json::object({
          {"entity", source}, {"type", "sprite"}, {"value", core::json::object({{"texture", missing}})},
        }));
        rig.inspect(source);
        rig.menu(SPRITE);
        rig.choose(COPY_VALUES);
        rig.inspect(target);
        const testing::log_capture logs;
        rig.settings();
        CHECK_FALSE(logs.contains("Pasted with missing references"));
        rig.choose(PASTE_NEW);
        CHECK(value_of(editor, target, SPRITE).root()["texture"].as_string() == missing);
        CHECK(logs.contains(core::log_level::WARN, "Pasted with missing references: texture (" + missing));
    }

    TEST_CASE("inspector_panel - a Sprite without clips shows a muted hint beside Animated") {
        sprite_rig rig = {};
        const auto object = rig.editor.create_entity("Picture");
        (void) rig.editor.ok("component.add", core::json::object({{"entity", object}, {"type", "sprite"}}));
        rig.inspect(object);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SPRITE, "/animated"));
        const auto &box = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::CHECKBOX, row.bounds));
        CHECK(text_of(box) == "Choose a sheet with clips.");
        CHECK(box.text == kit::colour_token::MUTED);
        rig.tick();
        CHECK_FALSE(has_component(rig.editor, object, POSE));
    }

    TEST_CASE("inspector_panel - Add Component offers Sprite alone and preserves standalone animation") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = editor.create_entity("Picture");
        rig.inspect(object);
        const auto &add = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY));
        activate(editor, rig.panel, rig.scope, add.id);
        rig.show();
        expand_component_groups(editor, rig.panel, rig.scope);
        CHECK(menu_item(POSE) == nullptr);
        REQUIRE(menu_item(SPRITE) != nullptr);
        click_menu_item(editor, rig.panel, rig.scope, SPRITE);
        REQUIRE(section_of(SPRITE) != nullptr);
        CHECK(row_in(SPRITE, "/frame") == nullptr);
        REQUIRE(row_in(SPRITE, "/animated") != nullptr);
        rig.tick();
        CHECK_FALSE(has_component(editor, object, POSE));
        (void) editor.ok("component.add", core::json::object({
          {"entity", object}, {"type", POSE}, {"value", core::json::object({{"clip", "Walk"}})},
        }));
        rig.show();
        CHECK(section_of(POSE) == nullptr);
        (void) editor.ok("component.remove", core::json::object({{"entity", object}, {"type", SPRITE}}));
        const auto count = editor.context().undo().cursor();
        rig.show();
        REQUIRE(section_of(POSE) != nullptr);
        CHECK(row_in(POSE, "/clip") != nullptr);
        CHECK(rig.clip(object) == "Walk");
        CHECK(editor.context().undo().cursor() == count);
        (void) editor.ok("component.remove", core::json::object({{"entity", object}, {"type", POSE}}));
        rig.show();
        CHECK(section_of(POSE) == nullptr);
    }

    TEST_CASE("inspector_panel - a still or the first clip adds a pose in the same Undo") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet());
        rig.inspect(object);
        REQUIRE(row_in(SPRITE, "/frame") != nullptr);
        CHECK_FALSE(has_component(editor, object, POSE));
        CHECK(row_in(SPRITE, "/speed") == nullptr);
        const auto count = editor.context().undo().cursor();
        rig.choose("/frame", "Leap");
        CHECK(value_of(editor, object, "sprite_animation.frame").root().as_string() == "Leap");
        CHECK(editor.context().undo().cursor() == count + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, object, POSE));
        rig.show();
        rig.tick();
        CHECK(editor.context().undo().cursor() == count + 1);
        CHECK(rig.clip(object) == "Rest");
        CHECK(section_of(POSE) == nullptr);
        for (const auto row : {"/frame", "/animated", "/clip", "/speed", "/loop"}) {
            CHECK(row_in(SPRITE, row) != nullptr);
        }
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, object, POSE));
        (void) editor.ok("history.redo");
        CHECK(rig.clip(object) == "Rest");
    }

    TEST_CASE("inspector_panel - Animated remembers the clip per picture across a preferences reload") {
        const testing::temp_directory directory = {};
        sprite_rig rig = {};
        auto &editor = rig.editor;
        editor.context().set_user_config_directory(directory.path());
        editor.context().set_keeps_column_widths(true);
        const auto fox = rig.sheet();
        const auto bird = rig.sheet("Bird.png", "Fly");
        const auto object = rig.add(fox, "Leap");
        rig.inspect(object);
        const auto revision = editor.context().undo().cursor();
        rig.tick();
        CHECK(editor.context().undo().cursor() == revision + 1);
        CHECK(rig.clip(object) == core::string_id{}.to_string());
        CHECK(row_in(SPRITE, "/clip") == nullptr);
        CHECK(value_of(editor, object, "sprite_animation.frame").root().as_string() == "Stand");
        CHECK(value_of(editor, object, "sprite_animation.speed").root().as_f32() == 2.0f);
        CHECK_FALSE(value_of(editor, object, "sprite_animation.loop").root().as_bool());
        const auto texture = [&](const std::string &id) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", object}, {"path", "sprite.texture"}, {"value", id},
            }));
            rig.show();
        };
        texture(bird);
        rig.tick();
        CHECK(rig.clip(object) == "Rest");
        rig.tick();
        texture(fox);
        editor.context().user_settings().spriteClips.clear();
        editor.context().set_user_settings(load_user_settings(directory.path()).settings);
        rig.tick();
        CHECK(rig.clip(object) == "Leap");
        rig.tick();
        auto &memory = editor.context().user_settings().spriteClips;
        REQUIRE(memory.size() == 2);
        for (auto &entry : memory) {
            entry.second = "Renamed";
        }
        rig.tick();
        CHECK(rig.clip(object) == core::string_id{}.to_string());
        rig.choose("/clip", "Rest");
        CHECK(rig.clip(object) == "Rest");
    }

    TEST_CASE("inspector_panel - a disabled pose wakes only on a deliberate choice") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet(), "Leap");
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", object}, {"type", POSE}, {"enabled", false},
        }));
        const auto id = editor.context().components().find(core::string_id(POSE));
        const auto enabled = [&] {
            return editor.scene().world().is_component_enabled(editor.scene().find_guid(uuid_of(object)), id);
        };
        rig.inspect(object);
        CHECK_FALSE(enabled());
        const auto count = editor.context().undo().cursor();
        rig.choose("/frame", "First Frame");
        CHECK(enabled());
        CHECK(editor.context().undo().cursor() == count + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(enabled());
        CHECK(value_of(editor, object, "sprite_animation.frame").root().as_string() == "Stand");
        CHECK(rig.clip(object) == "Leap");
    }

    TEST_CASE("inspector_panel - Sprite values copy paste and reset on their own real paths") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet(), "Leap");
        rig.inspect(object);
        capture_clipboard();
        rig.action("/clip", COPY_VALUE_ITEM);
        CHECK(gClipboard == "\"Leap\"");
        rig.action("/frame", PASTE_VALUE_ITEM);
        CHECK(value_of(editor, object, "sprite_animation.frame").root().as_string() == "Leap");
        rig.action("/frame", RESET_VALUE_ITEM);
        CHECK(value_of(editor, object, "sprite_animation.frame").root().as_string() == core::string_id{}.to_string());
        CHECK(rig.clip(object) == "Leap");
        gClipboard = "\"Unknown\"";
        open_field_menu(editor, rig.panel, rig.scope, SPRITE, kit::widget_kind::PROPERTY_ROW, "/clip");
        CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
        close_menu(editor, rig.panel, rig.scope);
        rig.action("/speed", RESET_VALUE_ITEM);
        CHECK(value_of(editor, object, "sprite_animation.speed").root().as_f32() == 1.0f);
        rig.action("/loop", RESET_VALUE_ITEM);
        CHECK(value_of(editor, object, "sprite_animation.loop").root().as_bool());
        rig.action("/clip", RESET_VALUE_ITEM);
        CHECK(row_in(SPRITE, "/loop") == nullptr);
        (void) editor.ok("history.undo");
        CHECK(rig.clip(object) == "Leap");
    }

    TEST_CASE("inspector_panel - mixed Sprites share names and return to their own clips in one Undo") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto first = rig.add(rig.sheet(), "Leap");
        const auto second = rig.add(rig.sheet("Bird.png", "Fly"), "Fly");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        rig.show();
        CHECK(section_of(POSE) == nullptr);
        rig.open_choices("/clip");
        CHECK(rig.choice("Leap") == 0);
        CHECK(rig.choice("Fly") == 0);
        REQUIRE(rig.choice("Rest") != 0);
        activate(editor, rig.panel, rig.scope, rig.choice("Rest"));
        CHECK(rig.clip(first) == "Rest");
        CHECK(rig.clip(second) == "Rest");
        (void) editor.ok("history.undo");
        rig.show();
        const auto count = editor.context().undo().cursor();
        rig.tick();
        CHECK(editor.context().undo().cursor() == count + 1);
        CHECK(rig.clip(first) == core::string_id{}.to_string());
        CHECK(rig.clip(second) == core::string_id{}.to_string());
        rig.tick();
        CHECK(editor.context().undo().cursor() == count + 2);
        CHECK(rig.clip(first) == "Leap");
        CHECK(rig.clip(second) == "Fly");
        (void) editor.ok("component.remove", core::json::object({{"entity", first}, {"type", POSE}}));
        rig.show();
        rig.tick();
        CHECK(rig.clip(first) == "Leap");
        CHECK(rig.clip(second) == "Fly");
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, first, POSE));
        CHECK(rig.clip(second) == "Fly");
    }

    TEST_CASE("inspector_panel - Animated pins Clip and only a kept edit brings its remembered choice home") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet(), "Leap");
        rig.inspect(object);
        for (const bool keep : {false, true}) {
            (void) editor.ok("play.start");
            rig.show();
            rig.tick();
            CHECK(editor.context().user_settings().spriteClips.empty());
            if (keep) {
                alt_click_row(editor, rig.panel, rig.scope, SPRITE, "/animated");
                REQUIRE(pins(editor).size() == 1);
                CHECK(pins(editor).front().component == POSE);
                CHECK(pins(editor).front().pointer == "/clip");
            }
            (void) editor.ok("play.stop");
            CHECK(editor.context().user_settings().spriteClips.size() == (keep ? 1u : 0u));
            CHECK(rig.clip(object) == (keep ? core::string_id{}.to_string() : "Leap"));
        }
        rig.show();
        rig.tick();
        CHECK(rig.clip(object) == "Leap");
    }

    TEST_CASE("inspector_panel - Sprite pin covers its added pose and removing that pin releases both parts") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet());
        rig.inspect(object);
        (void) editor.ok("play.start");
        rig.show();
        rig.tick();
        alt_click_row(editor, rig.panel, rig.scope, SPRITE, "/clip");
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor).front().component == POSE);
        CHECK(pins(editor).front().scope == persist_scope::COMPONENT);
        activate(editor, rig.panel, rig.scope, header_pin(SPRITE));
        REQUIRE(pins(editor).size() == 2);
        activate(editor, rig.panel, rig.scope, header_pin(SPRITE));
        CHECK(pins(editor).empty());
        activate(editor, rig.panel, rig.scope, header_pin(SPRITE));
        (void) editor.ok("play.stop");
        CHECK(rig.clip(object) == "Rest");
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, object, POSE));
        CHECK(has_component(editor, object, SPRITE));
    }

    TEST_CASE("inspector_panel - Copy as JSON preserves a plain Sprite and includes both parts for a pair") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet());
        rig.inspect(object);
        capture_clipboard();
        const auto menu = [&](std::string_view item) {
            const auto &header = CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE));
            right_click(editor, rig.panel, rig.scope, centre_of(header));
            check_section_menu(false);
            click_menu_item(editor, rig.panel, rig.scope, item);
        };
        const auto picture = value_of(editor, object, "sprite");
        menu(inspector_panel::COPY_JSON_ITEM);
        CHECK(gClipboard == picture.to_string(true));
        rig.tick();
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", object}, {"type", POSE}, {"enabled", false},
        }));
        rig.show();
        const auto &tick = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::CHECKBOX, section_of(SPRITE)->bounds));
        activate(editor, rig.panel, rig.scope, tick.id);
        const auto entity = editor.scene().find_guid(uuid_of(object));
        const auto &world = editor.scene().world();
        const auto pictureId = editor.context().components().find(core::string_id(SPRITE));
        const auto poseId = editor.context().components().find(core::string_id(POSE));
        CHECK_FALSE(world.is_component_enabled(entity, pictureId));
        CHECK_FALSE(world.is_component_enabled(entity, poseId));
        // A collapsed section has no values cached for the rows.
        activate(editor, rig.panel, rig.scope, section_of(SPRITE)->id);
        menu(inspector_panel::COPY_JSON_ITEM);
        const auto both = clipboard_json();
        CHECK(both.root()["sprite"] == picture.root());
        CHECK(both.root()["sprite_animation"]["clip"].as_string() == "Rest");
        CHECK_FALSE(both.root()["enabled"]["sprite"].as_bool(true));
        CHECK_FALSE(both.root()["enabled"]["sprite_animation"].as_bool(true));
        const auto count = editor.context().undo().cursor();
        menu(inspector_panel::REMOVE_ITEM);
        CHECK(editor.context().undo().cursor() == count + 1);
        CHECK_FALSE(has_component(editor, object, SPRITE));
        CHECK_FALSE(has_component(editor, object, POSE));
        (void) editor.ok("history.undo");
        CHECK(has_component(editor, object, SPRITE));
        CHECK(rig.clip(object) == "Rest");
        CHECK_FALSE(world.is_component_enabled(entity, pictureId));
        CHECK_FALSE(world.is_component_enabled(entity, poseId));
    }

    TEST_CASE("inspector_panel - Remove Sprite across a selection restores exactly the parts each object had") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto texture = rig.sheet();
        const auto still = rig.add(texture);
        const auto running = rig.add(texture, "Leap");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({still, running})}}));
        rig.show();
        const auto count = editor.context().undo().cursor();
        const auto &header = CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE));
        right_click(editor, rig.panel, rig.scope, centre_of(header));
        click_menu_item(editor, rig.panel, rig.scope, inspector_panel::REMOVE_ITEM);
        CHECK(editor.context().undo().cursor() == count + 1);
        CHECK_FALSE(has_component(editor, still, SPRITE));
        CHECK_FALSE(has_component(editor, running, SPRITE));
        CHECK_FALSE(has_component(editor, running, POSE));
        (void) editor.ok("history.undo");
        CHECK(has_component(editor, still, SPRITE));
        CHECK_FALSE(has_component(editor, still, POSE));
        CHECK(has_component(editor, running, SPRITE));
        CHECK(rig.clip(running) == "Leap");
        (void) editor.ok("history.redo");
        CHECK_FALSE(has_component(editor, running, POSE));
    }

    TEST_CASE("inspector_panel - Sprite prefab changes keep the added pose and its field paths") {
        sprite_rig rig = {};
        auto &editor = rig.editor;
        const auto object = rig.add(rig.sheet());
        (void) editor.ok("prefab.create", core::json::object({{"entity", object}, {"path", "prefabs/fox"}}));
        rig.inspect(object);
        rig.tick();
        rig.show();
        const auto button = [&](std::string_view key) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            REQUIRE_FALSE(item.has(kit::item_state_flags::DISABLED));
            activate(editor, rig.panel, rig.scope, item.id);
        };
        button(inspector_panel::REVERT_PREFAB_KEY);
        CHECK_FALSE(has_component(editor, object, POSE));
        (void) editor.ok("history.undo");
        CHECK(rig.clip(object) == "Rest");
        rig.show();
        rig.choose("/clip", "Leap");
        button(inspector_panel::APPLY_PREFAB_KEY);
        const auto file = editor.project_directory() / "assets" / "prefabs" / "fox.prefab.json";
        const auto saved = editor_test::read_text_file(file);
        CHECK(saved.find(POSE) != std::string::npos);
        CHECK(saved.find("Leap") != std::string::npos);
        rig.choose("/clip", "Rest");
        rig.show();
        button(inspector_panel::REVERT_PREFAB_KEY);
        CHECK(rig.clip(object) == "Leap");
    }
#endif

    TEST_CASE("inspector_panel - an unreadable component names the section and gives the reason") {
        editor_test::headless_editor editor = {};
        auto type = ecs::describe_component<inspector_test::mixer>();
        type.serializer.writeJson = [](const void *, core::json::writer &) -> core::result<void> {
            return core::make_error(core::error_code::IO_FAILURE, "no signal");
        };
        auto &scene = editor.scene();
        const auto registered = editor.context().engine_context().components->register_described(type);
        CONJURE_REQUIRE_OK(registered);
        const std::string guid = editor.create_entity("Silent");
        CONJURE_REQUIRE_OK(scene.world().add_raw(scene.find_guid(uuid_of(guid)), *registered));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(std::ranges::any_of(record().items(), [](const kit::record_item &item) {
            return text_of(item) == "Couldn't read Inspector mixer. No signal.";
        }));
    }

    TEST_CASE("inspector_panel - an unsaved value format still applies this session") {
        editor_test::headless_editor editor = {};
        editor.context().set_keeps_column_widths(true);
        const testing::temp_directory directory = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        keep_form(editor.context(), "sprite.colour", "hex");
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save the value format. "));
        CHECK(editor.log().contains(core::log_level::WARN, "This choice lasts for this session."));
    }

    TEST_CASE("inspector_panel - constructs over a drawer registry") {
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        CHECK(panel.title() == "Inspector");
        CHECK(panel.is_open());
        CHECK(panel.components_drawn() == 0);
        CHECK(panel.fields_marked() == 0);
        CHECK(panel.marker_reads() == 0);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK_FALSE(panel.reveal().pending());
        CHECK(panel.reveal().highlighted() == 0);
    }

    TEST_CASE("inspector_panel - scene gravity changes once, when a drag ends, not with every movement") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view key = "conjure.physics.gravity";
        const auto count = editor.context().undo().size();
        const math::vec2 from = centre_of(number_in("scene.physics", "/gravity", 1));
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(from.x, from.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        for (const f32 moved : {20.0f, 40.0f, 60.0f}) {
            io.AddMousePosEvent(from.x + moved, from.y);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            CHECK_FALSE(editor.scene().settings().root().contains(key));
            CHECK(editor.context().undo().size() == count);
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(editor.scene().settings().root().contains(key));
        CHECK(editor.context().undo().size() == count + 1);
    }

    TEST_CASE("inspector_panel - scene gravity commits one drag and resets to the project on request") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto count = editor.context().undo().size();
        constexpr std::string_view key = "conjure.physics.gravity";
        REQUIRE_FALSE(editor.scene().settings().root().contains(key));
        const auto &field = number_in("scene.physics", "/gravity", 1);
        drag_number(editor, panel, scope, field);
        const auto changed = editor.scene().settings().root()[key][1].as_f32();
        REQUIRE(editor.scene().settings().root()[key].is_array());
        CHECK(changed != -9.81f);
        CHECK(editor.context().undo().size() == count + 1);
        CHECK(editor.scene().roots().empty());
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in("scene.physics", "/gravity"));
        right_click(editor, panel, scope, {row.bounds.min.x + 38.0f, row.bounds.centre().y});
        click_menu_item(editor, panel, scope, "Use Project Default");
        CHECK_FALSE(editor.scene().settings().root().contains(key));
        CHECK(editor.context().undo().size() == count + 2);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().settings().root()[key][1].as_f32() == changed);
        (void) editor.ok("history.undo");
        CHECK_FALSE(editor.scene().settings().root().contains(key));
        editor.context().selection().clear();
        draw(editor, panel, scope);
        CHECK(section_of("scene.physics") == nullptr);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("inspector_panel - the first scene sky gesture creates one Environment and edits only the active one") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(editor.scene().roots().empty());
        const auto count = editor.context().undo().size();
        drag_number(editor, panel, scope, number_in("scene.sky", "/brightness", 0));
        REQUIRE(editor.scene().roots().size() == 1);
        const auto entity = editor.scene().roots().front().entity;
        CHECK(editor.scene().name_of(entity).view() == "Environment");
        const auto id = editor.scene().guid_of(entity).value().to_string();
        const auto brightness = value_of(editor, id, "environment.intensity").root().as_f32();
        CHECK(brightness > 1.0f);
        CHECK(editor.context().undo().size() == count + 1);
        (void) editor.ok("history.undo");
        REQUIRE(editor.scene().roots().empty());
        (void) editor.ok("history.redo");
        CHECK(value_of(editor, id, "environment.intensity").root().as_f32() == brightness);

        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", id}, {"type", "environment"}, {"enabled", false},
        }));
        const auto active = editor.create_entity("Active");
        const auto other = editor.create_entity("Other");
        for (const auto &guid : {active, other}) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "environment"}}));
        }
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        type_into(editor, panel, scope, number_in("scene.sky", "/rotation", 0).id, "90");
        CHECK(value_of(editor, active, "environment.rotationRadians").root().as_f32() == doctest::Approx(1.5707963f));
        CHECK(value_of(editor, id, "environment.rotationRadians").root().as_f32() == 0.0f);
        CHECK(value_of(editor, other, "environment.rotationRadians").root().as_f32() == 0.0f);
        type_into(editor, panel, scope, number_in("scene.sky", "/brightness", 0).id, "-1");
        CHECK(value_of(editor, active, "environment.intensity").root().as_f32() >= 0.0f);
    }

    TEST_CASE("inspector_panel - a switched-off Environment is not the scene's sky") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto off = editor.create_entity("Off");
        (void) editor.ok("component.add", core::json::object({{"entity", off}, {"type", "environment"}}));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", off}, {"type", "environment"}, {"enabled", false},
        }));
        const auto before = value_of(editor, off, "environment.intensity").root().as_f32();
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        drag_number(editor, panel, scope, number_in("scene.sky", "/brightness", 0));
        CHECK(value_of(editor, off, "environment.intensity").root().as_f32() == before);
        // The scene had no sky that shows, so the edit made one beside the one that is off.
        CHECK(editor.scene().roots().size() == 2);
    }

    TEST_CASE("inspector_panel - a sky picture can be picked and cleared or abandoned without a stale edit") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().selection().select_scene();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in("scene.sky", "/environment"));
        const auto &slot = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::ASSET_SLOT, row.bounds));
        CHECK(slot.bounds.height() >= 44.0f);
        CHECK(record().find("slot_clear") == nullptr);
        const auto count = editor.context().undo().size();
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find("slot_pick")).id);
        kit_test::type_text("day.hdr");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(record().count(kit::widget_kind::GRID_TILE) == 1);
        u32 tile = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::GRID_TILE) {
                tile = item.id;
            }
        }
        REQUIRE(tile != 0);
        SUBCASE("blank selection") {
            editor.context().selection().clear();
            activate(editor, panel, scope, tile);
            CHECK(editor.context().undo().size() == count);
            CHECK(editor.scene().roots().empty());
        }
        SUBCASE("set and clear") {
            activate(editor, panel, scope, tile);
            REQUIRE(editor.scene().roots().size() == 1);
            const auto id = editor.scene().guid_of(editor.scene().roots().front().entity).value().to_string();
            const auto sky = value_of(editor, id, "environment.environment");
            REQUIRE_FALSE(sky.root().as_string().empty());
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find("slot_clear")).id);
            CHECK(editor.scene().roots().size() == 1);
            CHECK(value_of(editor, id, "environment.environment") != sky);
            CHECK(editor.context().undo().size() == count + 2);
            (void) editor.ok("history.undo");
            CHECK(value_of(editor, id, "environment.environment") == sky);
            (void) editor.ok("history.undo");
            CHECK(editor.scene().roots().empty());
            (void) editor.ok("history.redo");
            CHECK(value_of(editor, id, "environment.environment") == sky);

            // An engine sky is cooked only if the saved scene really depends on it.
            (void) editor.ok("scene.save");
            testing::temp_directory output = {};
            const auto game = output.path() / "game";
            (void) editor.ok("project.export", core::json::object({
              {"directory", game.generic_string()}, {"copyRuntime", false}, {"publishManaged", false},
            }));
            core::vfs::native_file_system files(game / "cooked", true);
            assets::pack_reader pack = {};
            CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
            CHECK(pack.find_by_name("engine://skies/day.hdr") != nullptr);
        }
    }
#endif

    TEST_CASE("inspector_panel - draws every component of the selected entity and nothing without a selection") {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        CHECK(panel.components_drawn() == 0);
        const kit::record_item *empty = record().find("empty");
        REQUIRE(empty != nullptr);
        CHECK(empty->kind == kit::widget_kind::EMPTY_STATE);
        CHECK(text_of(*empty) == "Nothing selected.");
        const std::string guid = editor.create_entity("Inspected");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.Thing"},
            {"fields", core::json::object({{"speed", 2.0f}})},
          })
        );
        register_script_class(editor, "Game.Tuned", {"speed"});
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Tuned"}}));
#endif
        select(editor, guid);
        const u64 revision = editor.context().revision();
        draw(editor, panel, scope);
        // editor UX round 2, item 13a: the user components alone (transform, sprite, camera and the script), the
        // entity's own ones being the entity block's and the Entity section's.
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(panel.components_drawn() == 4);
#else
        CHECK(panel.components_drawn() == 3);
#endif
        // A section per component, titled as people read it, the script's by its class with its namespace as tag.
        REQUIRE(section_of(TRANSFORM) != nullptr);
        CHECK(text_of(*section_of(TRANSFORM)) == "Transform");
        REQUIRE(section_of(SPRITE) != nullptr);
        CHECK(text_of(*section_of(SPRITE)) == "Sprite");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A lost class has its own warning and names the class on the header.
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
        const kit::record_item *lost = inside(kit::widget_kind::LABEL, section_of(SCRIPT_SECTION)->bounds);
        REQUIRE(lost != nullptr);
        CHECK(text_of(*lost) == "Game.Thing");
        // A known one is titled by its class's own name, its namespace the tag.
        const kit::record_item *tuned = section_of("conjure.scripting.script_component[1]");
        REQUIRE(tuned != nullptr);
        CHECK(text_of(*tuned) == "Tuned");
        const kit::record_item *tag = inside(kit::widget_kind::LABEL, tuned->bounds);
        REQUIRE(tag != nullptr);
        CHECK(text_of(*tag) == "Game");
        CHECK(tag->role == kit::type_role::MONO);
        CHECK(tag->text == kit::colour_token::ACCENT);
#endif
        // Drawing never edits: the revision stays.
        CHECK(editor.context().revision() == revision);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        draw(editor, panel, scope);
        CHECK(panel.components_drawn() == 0);
        // A selection that names an entity no longer there (set before the selection drops it): the panel says so.
        editor.context().selection().set(std::vector<core::uuid>{uuid_of(guid)});
        draw(editor, panel, scope);
        CHECK(panel.components_drawn() == 0);
        const kit::record_item *gone = record().find("empty");
        REQUIRE(gone != nullptr);
        CHECK(text_of(*gone) == "The selected entity no longer exists.");
    }

    TEST_CASE("inspector_panel - Light has its own switch, stays editable off, and marks a change during Play") {
        editor_test::headless_editor editor = {};
        const auto other = editor.create_entity("Other");
        const auto guid = editor.create_entity("Lamp");
        for (const auto &id : {other, guid}) {
            (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "light"}}));
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, guid})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        constexpr std::string_view light = "conjure.renderer.light";
        const auto switch_item = [&] {
            const auto *section = section_of(light);
            REQUIRE(section != nullptr);
            const auto *item = inside(kit::widget_kind::CHECKBOX, section->bounds);
            REQUIRE(item != nullptr);
            return *item;
        };
        const auto read = [&](const std::string &id) {
            return editor.ok("component.get", core::json::object({
              {"entity", id}, {"path", "light.lightData.intensity"},
            }));
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(TRANSFORM) != nullptr);
        CHECK(inside(kit::widget_kind::CHECKBOX, section_of(TRANSFORM)->bounds) == nullptr);
        const auto start = switch_item();
        const auto rows = record().count(kit::widget_kind::PROPERTY_ROW);
        const auto depth = editor.context().undo().cursor();
        activate(editor, panel, scope, start.id);
        CHECK(editor.context().undo().cursor() == depth + 1);
        CHECK_FALSE(read(guid).root()["enabled"].as_bool(true));
        CHECK_FALSE(read(other).root()["enabled"].as_bool(true));
        CHECK(section_of(light)->text == kit::colour_token::MUTED);
        CHECK(record().count(kit::widget_kind::PROPERTY_ROW) == rows);
        (void) editor.ok("history.undo");
        CHECK(read(guid).root()["enabled"].as_bool());
        CHECK(read(other).root()["enabled"].as_bool());
        (void) editor.ok("history.redo");
        CHECK_FALSE(read(guid).root()["enabled"].as_bool(true));
        CHECK_FALSE(read(other).root()["enabled"].as_bool(true));
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "light.lightData.intensity"}, {"value", 3.0f},
        }));
        (void) editor.ok("play.start");
        select(editor, guid);
        draw(editor, panel, scope);
        CHECK(switch_item().bounds.min.x == start.bounds.min.x);
        activate(editor, panel, scope, switch_item().id);
        CHECK(read(guid).root()["enabled"].as_bool());
        CHECK(read(guid).root()["value"].as_f32() == 3.0f);
        CHECK(inside(kit::widget_kind::DOT, section_of(light)->bounds) != nullptr);
        (void) editor.ok("play.stop");
        select(editor, guid);
        draw(editor, panel, scope);
        CHECK(switch_item().bounds.min.x == start.bounds.min.x);
        CHECK_FALSE(read(guid).root()["enabled"].as_bool(true));
    }

    TEST_CASE("inspector_panel - section headers draw their title in strong on head, in High contrast and Midnight") {
        std::string_view name = "";
        SUBCASE("High contrast") {
            name = "High contrast";
        }
        SUBCASE("Midnight") {
            name = "Midnight";
        }
        CAPTURE(name);
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().themes().request(name);
        REQUIRE(editor.context().themes().active().name == name);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *header = section_of(TRANSFORM);
        REQUIRE(header != nullptr);
        CHECK(header->fill == kit::colour_token::HEAD);
        CHECK(header->text == kit::colour_token::STRONG);
        CHECK(header->role == kit::type_role::HEADING);
        // The rows' labels are muted, beneath.
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        CHECK(position->text == kit::colour_token::MUTED);
        CHECK(text_of(*position) == "Position");
        // Collapsed, a header keeps its look and its rows go.
        activate(editor, panel, scope, header->id);
        REQUIRE(section_of(TRANSFORM) != nullptr);
        CHECK(section_of(TRANSFORM)->fill == kit::colour_token::HEAD);
        CHECK(row_in(TRANSFORM, "/position") == nullptr);
    }

    TEST_CASE("inspector_panel - the body spans the panel from edge to edge, its sections the mockup's geometry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const ImGuiWindow *content = content_window();
        const ImGuiWindow *window = content->ParentWindow;
        REQUIRE(window != nullptr);
        // No window padding (kit::panel_shell::set_flush): the content child begins at the window's inner edge.
        CHECK(content->Pos.x == doctest::Approx(window->InnerRect.Min.x));
        CHECK(content->Size.x == doctest::Approx(window->InnerRect.GetWidth()));
        const kit::record_item *header = section_of(TRANSFORM);
        REQUIRE(header != nullptr);
        CHECK(header->bounds.min.x == doctest::Approx(content->Pos.x));
        CHECK(header->bounds.height() == doctest::Approx(28.0f));
        // A row's slots at 340 px less the scrollbar it may show: the label from 22, the pin column only in play.
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        CHECK(position->bounds.height() == doctest::Approx(22.0f));
        CHECK(inside(kit::widget_kind::PIN_TOGGLE, position->bounds) == nullptr);
    }

    TEST_CASE("inspector_panel - #419 at the default dock width Transform's numbers hold -90.25 whole") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.position"}, {"value", core::json::array({-90.25, -90.25, -90.25})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(900.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(uiKit.kit().applied_theme().has_value());
        const theme applied = *uiKit.kit().applied_theme();
        for (const f32 scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(applied, scale);
            CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(applied, scale, folders));
            uiKit.kit().set_metrics(nullptr);
            for (int frame = 0; frame < 3; ++frame) {
                draw(editor, panel, scope, ImVec2(340.0f * scale, PANEL_SIZE.y));
            }
            for (usize component = 0; component < 3; ++component) {
                CAPTURE(component);
                const kit::record_item &field = number_in(TRANSFORM, "/position", component);
                CHECK(text_of(field) == "-90.25");
                // The record holds the whole text of a cut number too: what is drawn tells.
                CHECK(drawn_number(*uiKit.kit().type().font(kit::type_role::MONO), field.bounds) == "-90.25");
            }
        }
    }

    TEST_CASE("inspector_panel - reopening keeps the split chosen by dragging a transform row") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto first_field = []() -> f32 {
            const kit::record_item *row = row_in(TRANSFORM, "/position");
            REQUIRE(row != nullptr);
            const kit::record_item *field = inside(kit::widget_kind::NUMBER_FIELD, row->bounds);
            REQUIRE(field != nullptr);
            return field->bounds.min.x;
        };
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        const kit::property_row_slots slots = kit::arrange_property_row(position->bounds, uiKit.kit().tokens());
        const math::vec2 from((slots.label.max.x + slots.values.min.x) * 0.5f, position->bounds.centre().y);
        const math::vec2 to = from + math::vec2(16.0f, 0.0f);
        const f32 before = first_field();
        const auto mouse = [&](math::vec2 point, bool held) {
            scope.set_mouse(point, held);
            draw(editor, panel, scope);
        };
        mouse(from, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        mouse(from, true);
        mouse(to, true);
        mouse(to, false);
        CHECK(first_field() == before + 16.0f);
        panel.set_open(false);
        draw(editor, panel, scope);
        CHECK(row_in(TRANSFORM, "/position") == nullptr);
        panel.set_open(true);
        draw(editor, panel, scope);
        CHECK(first_field() == before + 16.0f);
    }

    // C1 round 5, the owner's words on the round 4 pictures: "I think width should be per component, a single line
    // running from the header bar to the bottom of it's panel, so you can then resize individual components rather
    // than the whole inspector." Each component's section keeps its own label width, by its type (a script's by its
    // class), whichever entity shows it.

    namespace {
        /// <summary>
        /// The first property row the last frame drew in the section 'section', or nullptr.
        /// </summary>
        [[nodiscard]] const kit::record_item *first_row_in(std::string_view section) {
            bool inside = false;
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::SECTION) {
                    if (inside) {
                        return nullptr;
                    }
                    inside = record().key_of(item) == section;
                    continue;
                }
                if (inside && item.kind == kit::widget_kind::PROPERTY_ROW) {
                    return &item;
                }
            }
            return nullptr;
        }

        /// <summary>
        /// Where the values of 'row' begin: the leftmost item recorded after it (up to the next row, group or section)
        /// inside its bounds, its status marks left out.
        /// </summary>
        [[nodiscard]] f32 values_left(const kit::record_item *row) {
            REQUIRE(row != nullptr);
            const std::span<const kit::record_item> items = record().items();
            const usize start = static_cast<usize>(row - items.data());
            f32 left = FLT_MAX;
            for (usize index = start + 1; index < items.size(); ++index) {
                const kit::record_item &item = items[index];
                if (item.kind == kit::widget_kind::PROPERTY_ROW || item.kind == kit::widget_kind::PROPERTY_GROUP ||
                    item.kind == kit::widget_kind::SECTION) {
                    break;
                }
                // The lock of a scale stands beside the label.
                const bool mark = item.kind == kit::widget_kind::DOT || item.kind == kit::widget_kind::PIN_TOGGLE ||
                  record().key_of(item) == "lock";
                const bool within = item.bounds.min.x >= row->bounds.min.x &&
                  item.bounds.max.x <= row->bounds.max.x + 0.5f &&
                  item.bounds.min.y >= row->bounds.min.y - 0.5f && item.bounds.max.y <= row->bounds.max.y + 0.5f;
                if (!mark && within) {
                    left = std::min(left, item.bounds.min.x);
                }
            }
            REQUIRE(left < FLT_MAX);
            return left;
        }

        /// <summary>
        /// A drag of the divider of 'row' (from the middle of its label gap, kit_test::label_gap) by 'by'.
        /// </summary>
        void drag_divider(
          editor_test::headless_editor &editor,
          inspector_panel &panel,
          imgui_frame_scope &scope,
          const kit::record_item *row,
          f32 by
        ) {
            const f32 gap = kit_test::label_gap(kit::require_kit().tokens());
            const math::vec2 from(values_left(row) - gap * 0.5f, row->bounds.centre().y);
            const math::vec2 to = from + math::vec2(by, 0.0f);
            const auto mouse = [&](math::vec2 point, bool held) {
                scope.set_mouse(point, held);
                draw(editor, panel, scope);
            };
            mouse(from, false);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
            mouse(from, true);
            mouse(to, true);
            mouse(to, false);
            mouse(math::vec2(1.0f, 1.0f), false);
        }
    }

    TEST_CASE("inspector_panel - dragging Transform's divider moves Transform's rows only, not the Entity section's or "
      "the Sprite's") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const f32 layer = values_left(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY));
        const f32 position = values_left(row_in(TRANSFORM, "/position"));
        const f32 sprite = values_left(first_row_in(SPRITE));
        // At rest every section has the default: one x for all the values (the mock-up's alignment).
        CHECK(layer == position);
        CHECK(sprite == position);
        drag_divider(editor, panel, scope, row_in(TRANSFORM, "/position"), 16.0f);
        CHECK(values_left(row_in(TRANSFORM, "/position")) == position + 16.0f);
        CHECK(values_left(row_in(TRANSFORM, "/scale")) == position + 16.0f);
        CHECK(values_left(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY)) == layer);
        CHECK(values_left(first_row_in(SPRITE)) == sprite);
        // Then the Sprite's, the other way: Transform keeps its own.
        drag_divider(editor, panel, scope, first_row_in(SPRITE), -12.0f);
        CHECK(values_left(first_row_in(SPRITE)) == sprite - 12.0f);
        CHECK(values_left(row_in(TRANSFORM, "/position")) == position + 16.0f);
        CHECK(values_left(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY)) == layer);
    }

    TEST_CASE("inspector_panel - a component type keeps its width whichever entity is selected") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const f32 position = values_left(row_in(TRANSFORM, "/position"));
        drag_divider(editor, panel, scope, row_in(TRANSFORM, "/position"), 20.0f);
        REQUIRE(values_left(row_in(TRANSFORM, "/position")) == position + 20.0f);
        // Another entity's Transform shows the width dragged, and so does the first one's again.
        select(editor, second);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(values_left(row_in(TRANSFORM, "/position")) == position + 20.0f);
        CHECK(values_left(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY)) == position);
        select(editor, first);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(values_left(row_in(TRANSFORM, "/position")) == position + 20.0f);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - a script class keeps its width across entities and slots, another class its own") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", {"speed"});
        register_script_class(editor, "Game.Tuned", {"count"});
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        const auto attach = [&editor](const std::string &guid, std::string_view name, std::string_view field) {
            (void) editor.ok(
              "script.attach",
              core::json::object({
                {"entity", guid},
                {"className", std::string(name)},
                {"fields", core::json::object({{std::string(field), 1}})},
              })
            );
        };
        attach(first, "Game.Mover", "speed");
        // On the second entity Mover is the second script, after a Tuned.
        attach(second, "Game.Tuned", "count");
        attach(second, "Game.Mover", "speed");
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND_SCRIPT = "conjure.scripting.script_component[1]";
        const f32 start = values_left(first_row_in(SCRIPT_SECTION));
        drag_divider(editor, panel, scope, first_row_in(SCRIPT_SECTION), -14.0f);
        REQUIRE(values_left(first_row_in(SCRIPT_SECTION)) == start - 14.0f);
        CHECK(values_left(row_in(TRANSFORM, "/position")) == start);
        select(editor, second);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // Mover in the second slot shows its class's width; Tuned keeps the default.
        CHECK(values_left(first_row_in(SECOND_SCRIPT)) == start - 14.0f);
        CHECK(values_left(first_row_in(SCRIPT_SECTION)) == start);
    }
#endif

    /*-----------------------------------------------------------------------*/
    // The entity block

    TEST_CASE("inspector_panel - the entity block renames and switches the entity off and on, its guid only in "
      "Advanced") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *name = record().find("##name");
        REQUIRE(name != nullptr);
        CHECK(name->kind == kit::widget_kind::TEXT_FIELD);
        CHECK(name->role == kit::type_role::TITLE);
        CHECK(name->bounds.height() == doctest::Approx(26.0f));
        CHECK(text_of(*name) == "Thing");
        // editor UX round 2, item 13: the guid is shown only in Advanced (off by default), as the Entity section's
        // read-only Guid row in MONO, in full.
        const auto guid_shown = [&]() {
            for (const kit::record_item &item : record().items()) {
                if (text_of(item).find(guid) != std::string_view::npos) {
                    return true;
                }
            }
            return false;
        };
        CHECK_FALSE(panel.advanced());
        CHECK_FALSE(guid_shown());
        CHECK(row_in(ENTITY_SECTION, inspector_panel::GUID_KEY) == nullptr);
        panel.set_advanced(true);
        draw(editor, panel, scope);
        const kit::record_item *guidRow = row_in(ENTITY_SECTION, inspector_panel::GUID_KEY);
        REQUIRE(guidRow != nullptr);
        CHECK(text_of(*guidRow) == "Guid");
        const kit::record_item *guidField = inside(kit::widget_kind::TEXT_FIELD, guidRow->bounds);
        REQUIRE(guidField != nullptr);
        CHECK(text_of(*guidField) == guid);
        CHECK(guidField->role == kit::type_role::MONO);
        panel.set_advanced(false);
        draw(editor, panel, scope);
        CHECK_FALSE(guid_shown());
        // No entity pin while editing: pins exist only in play.
        CHECK(entity_pin() == 0);

        type_into(editor, panel, scope, name->id, "Renamed");
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        CHECK(info.root()["name"].as_string() == "Renamed");
        // The same name again is no rename (no entry in the history).
        const usize entries = editor.context().undo().entries().size();
        type_into(editor, panel, scope, record().find("##name")->id, "Renamed");
        CHECK(editor.context().undo().entries().size() == entries);

        const kit::record_item *enabled = record().find(inspector_panel::ENABLED_KEY);
        REQUIRE(enabled != nullptr);
        CHECK(enabled->kind == kit::widget_kind::CHECKBOX);
        activate(editor, panel, scope, enabled->id);
        CHECK_FALSE(editor.context().scene().is_enabled(editor.context().scene().find_guid(uuid_of(guid))));
        activate(editor, panel, scope, record().find(inspector_panel::ENABLED_KEY)->id);
        CHECK(editor.context().scene().is_enabled(editor.context().scene().find_guid(uuid_of(guid))));
    }

    TEST_CASE("inspector_panel - in play Tab goes from the checkbox to the name, the entity pin, then the settings") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // The keyboard in the panel's content: as a click on it would leave it.
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(PANEL_SIZE, ImGuiCond_Always);
            panel.draw(editor.context());
            ImGui::FocusWindow(const_cast<ImGuiWindow *>(content_window()));
        }
        scope.end_frame();
        draw(editor, panel, scope);
        const u32 checkbox = record().find(inspector_panel::ENABLED_KEY)->id;
        const u32 name = record().find("##name")->id;
        const u32 pin = entity_pin();
        REQUIRE(pin != 0);
        const u32 settings = record().find(inspector_panel::SETTINGS_KEY)->id;
        const auto tab = [&] {
            kit_test::key(ImGuiKey_Tab, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Tab, false);
            draw(editor, panel, scope);
        };
        ImGuiContext &imgui = *ImGui::GetCurrentContext();
        // Tab until the keyboard's cursor shows on the checkbox (the first Tab only shows the cursor where it is).
        for (int press = 0; press < 12 && !(imgui.NavId == checkbox && imgui.NavCursorVisible); ++press) {
            tab();
        }
        REQUIRE(imgui.NavId == checkbox);
        REQUIRE(imgui.NavCursorVisible);
        // Left to right as drawn: the name field, the entity pin, then (editor UX round 2, item 12) the settings button
        // at the row's right edge.
        tab();
        CHECK(imgui.NavId == name);
        tab();
        CHECK(imgui.NavId == pin);
        tab();
        CHECK(imgui.NavId == settings);
        // Focus alone, never an edit or a press: nothing was renamed or pinned, and no menu opened.
        CHECK(editor.context().play().persisted().empty());
        CHECK(menu_item(inspector_panel::ADVANCED_ITEM) == nullptr);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - Tab carries on typing in the next number of Scale") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Crate");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        ImGui::ActivateItemByID(number_in(TRANSFORM, "/scale", 0).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const char *text : {"2", "3", "4"}) {
            kit_test::type_text(text);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Tab, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Tab, false);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        }
        const auto local = editor.scene().local_transform_of(editor.scene().find_guid(*core::uuid::parse(guid)));
        REQUIRE(local.has_value());
        CHECK(local->scale == math::vec3(2.0f, 3.0f, 4.0f));
    }

    TEST_CASE("inspector_panel - the entity pin is an icon with its accessible name and no text") {
        // editor UX round 2, item 12: the pin alone, without the word "Entity"; named by what it does.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *pin = record().find(inspector_panel::ENTITY_PIN_KEY);
        REQUIRE(pin != nullptr);
        CHECK(text_of(*pin) == "Pin: keep the whole entity as it is when play stops.");
        // No label of the word on the row, and the pin as wide as a compact icon button, square-ish.
        const kit::record_item *name = record().find("##name");
        REQUIRE(name != nullptr);
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && item.bounds.min.y >= name->bounds.min.y &&
                item.bounds.max.y <= name->bounds.max.y) {
                CHECK(text_of(item) != "Entity");
            }
        }
        CHECK(pin->bounds.width() <= pin->bounds.height() + 8.0f);
        // Its name follows its state.
        activate(editor, panel, scope, pin->id);
        REQUIRE(pins(editor).size() == 1);
        const kit::record_item *pinned = record().find(inspector_panel::ENTITY_PIN_KEY);
        REQUIRE(pinned != nullptr);
        CHECK(text_of(*pinned) == "Pinned: the whole entity is kept when play stops. Click to unpin.");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - the settings button opens the settings menu, Advanced first and off by default") {
        // editor UX round 2, item 12: the button at the end of the name row, while editing and in play.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *settings = record().find(inspector_panel::SETTINGS_KEY);
        REQUIRE(settings != nullptr);
        CHECK(text_of(*settings) == "Inspector settings");
        const kit::record_item *name = record().find("##name");
        REQUIRE(name != nullptr);
        CHECK(settings->bounds.min.x >= name->bounds.max.x);
        CHECK(settings->bounds.min.y >= name->bounds.min.y - 1.0f);
        CHECK(settings->bounds.max.y <= name->bounds.max.y + 1.0f);
        CHECK(menu_item(inspector_panel::ADVANCED_ITEM) == nullptr);
        activate(editor, panel, scope, settings->id);
        draw(editor, panel, scope);
        // The menu's first item is Advanced, unchecked.
        const kit::record_item *first = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::MENU_ITEM) {
                first = &item;
                break;
            }
        }
        REQUIRE(first != nullptr);
        CHECK(record().key_of(*first) == inspector_panel::ADVANCED_ITEM);
        CHECK(text_of(*first).find("Advanced") != std::string_view::npos);
        CHECK_FALSE(panel.advanced());
        // In play the pin sits left of it.
        click_menu_item(editor, panel, scope, inspector_panel::ADVANCED_ITEM);
        CHECK(panel.advanced());
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *pin = record().find(inspector_panel::ENTITY_PIN_KEY);
        REQUIRE(pin != nullptr);
        CHECK(pin->bounds.max.x <= record().find(inspector_panel::SETTINGS_KEY)->bounds.min.x);
        CHECK(pin->bounds.min.x >= record().find("##name")->bounds.max.x);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - code sweep F525 an unfinished name edit never lands on the entity selected next") {
        // The name field is one widget whatever the entity: an edit left open while another entity was selected (an
        // agent's selection.set) committed its text into the next entity's name. It renames the entity it began on.
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        ImGui::ActivateItemByID(record().find("##name")->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        kit_test::type_text("Typed");
        draw(editor, panel, scope);
        // Another entity is selected while the edit is open, then the edit ends (Enter).
        select(editor, second);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw(editor, panel, scope);
        const auto name_of = [&](const std::string &guid) {
            const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return std::string(info.root()["name"].as_string());
        };
        CHECK(name_of(second) == "Second");
        CHECK(name_of(first) == "Typed");
        CHECK(text_of(*record().find("##name")) == "Second");
        // Shown again, the first is as renamed, and nothing more is written to either.
        select(editor, first);
        const usize entries = editor.context().undo().entries().size();
        for (int frame = 0; frame < 3; ++frame) {
            draw(editor, panel, scope);
        }
        CHECK(text_of(*record().find("##name")) == "Typed");
        CHECK(name_of(second) == "Second");
        CHECK(editor.context().undo().entries().size() == entries);
        // An edit cancelled with Escape renames nothing, and leaves no target for the next one.
        ImGui::ActivateItemByID(record().find("##name")->id);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        kit_test::type_text("Dropped");
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw(editor, panel, scope);
        CHECK(name_of(first) == "Typed");
        select(editor, second);
        draw(editor, panel, scope);
        type_into(editor, panel, scope, record().find("##name")->id, "Renamed");
        CHECK(name_of(second) == "Renamed");
        CHECK(name_of(first) == "Typed");
    }

    TEST_CASE("inspector_panel - a name typed before selecting both objects stays with the first") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        const auto secondName = std::string(editor.scene().name_of(editor.scene().find_guid(uuid_of(second))).view());
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto nameId = CONJURE_REQUIRE_NOT_NULL(record().find("##name")).id;
        ImGui::ActivateItemByID(nameId);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        kit_test::type_text("Typed");
        draw(editor, panel, scope);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        draw(editor, panel, scope);
        ImGui::ActivateItemByID(number_in(TRANSFORM, "/position", 0).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        REQUIRE(kit::current()->edits().pending_owner() == nameId);
        select(editor, second);
        draw(editor, panel, scope);
        CHECK(editor.scene().name_of(editor.scene().find_guid(uuid_of(first))).view() == "Typed");
        CHECK(editor.scene().name_of(editor.scene().find_guid(uuid_of(second))).view() == secondName);
    }

    TEST_CASE("inspector_panel - several selected show their count and keep the last as primary") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        bool noted = false;
        for (const kit::record_item &item : record().items()) {
            noted = noted || text_of(item) == "2 entities selected; showing the one selected last.";
        }
        CHECK_FALSE(noted);
        // The primary: the last of the selection's order.
        REQUIRE(record().find("##name") != nullptr);
        CHECK(text_of(*record().find("##name")) == "2 objects");
        CHECK(editor.context().selection().primary() == uuid_of(second));
        // One selected: no note.
        select(editor, first);
        draw(editor, panel, scope);
        REQUIRE(record().find("##name") != nullptr);
        CHECK(text_of(*record().find("##name")) == "First");
        for (const kit::record_item &item : record().items()) {
            CHECK(text_of(item).find("entities selected") == std::string_view::npos);
        }
    }

    TEST_CASE("inspector_panel - reading the prefab banner leaves the instance marker unchanged") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        select(editor, root);
        draw(editor, panel, scope);
        REQUIRE(record().find("prefab") != nullptr);
        auto &world = editor.scene().world();
        const auto before = world.version();
        world.bump_version();
        draw(editor, panel, scope);
        REQUIRE(record().find("prefab") != nullptr);
        CHECK(world.view<const scene::prefab_instance>().changed<scene::prefab_instance>(before).entity_count() == 0);
    }

    TEST_CASE("inspector_panel - Apply and Revert never follow a command to a different prefab") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        (void) editor.ok("prefab.create", core::json::object({{"entity", first}, {"path", "prefabs/one"}}));
        (void) editor.ok("prefab.create", core::json::object({{"entity", second}, {"path", "prefabs/two"}}));
        for (const auto &guid : {first, second}) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        }
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto file = editor.project_directory() / "assets" / "prefabs" / "two.prefab.json";
        const auto before = editor_test::read_text_file(file);
        auto key = inspector_panel::APPLY_PREFAB_KEY;
        SUBCASE("Apply") {}
        SUBCASE("Revert") {
            key = inspector_panel::REVERT_PREFAB_KEY;
        }
        const auto &action = CONJURE_REQUIRE_NOT_NULL(record().find(key));
        REQUIRE_FALSE(action.has(kit::item_state_flags::DISABLED));
        ImGui::ActivateItemByID(action.id);
        select(editor, second);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(has_component(editor, second, SPRITE));
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("inspector_panel - Changes starts on the last copy and switching never edits the selection") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", first}, {"path", "prefabs/car"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", "prefabs/car.prefab.json"}, {"name", "Car 2"}
        }));
        const std::string second(placed.root()["guids"][0].as_string());
        (void) editor.create_entity("Lamp", first);
        const auto seat = editor.create_entity("Seat", second);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        // The Hierarchy names a scene after its file, which a renamed file changes and the scene's own name does not.
        editor.context().set_scene_path("assets://scenes/garage.scene.json");
        REQUIRE(editor.context().scene().name() != "garage");
        const auto steps = editor.context().undo().size();
        const auto revision = editor.context().revision();
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto press = [&](std::string_view key) {
            const auto &action = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            REQUIRE_FALSE(action.has(kit::item_state_flags::DISABLED));
            activate(editor, panel, scope, action.id);
            draw(editor, panel, scope);
        };
        const auto shows = [&](std::string_view title) {
            return std::ranges::any_of(record().items(), [&](const auto &item) {
                return record().key_of(item) == "change" && text_of(item) == title;
            });
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        press(inspector_panel::CHANGES_PREFAB_KEY);
        CHECK(shows("Seat"));
        CHECK_FALSE(shows("Lamp"));
        for (const auto key : {"Apply", "Revert", "confirm", "alternative"}) {
            const auto &action = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            CHECK_FALSE(action.has(kit::item_state_flags::DISABLED));
        }
        CHECK(text_of(CONJURE_REQUIRE_NOT_NULL(record().find("alternative"))) == "Revert All");
        CHECK(text_of(CONJURE_REQUIRE_NOT_NULL(record().find("confirm"))) == "Apply All");
        press("copy");
        u32 pick = 0;
        usize choices = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW) {
                ++choices;
                CHECK(text_of(item).starts_with("garage / "));
                if (text_of(item).ends_with(" / Car")) {
                    pick = item.id;
                }
            }
        }
        REQUIRE(choices == 2);
        REQUIRE(pick != 0);
        activate(editor, panel, scope, pick);
        draw(editor, panel, scope);
        CHECK(shows("Lamp"));
        CHECK_FALSE(shows("Seat"));
        CHECK(editor.context().selection().primary() == uuid_of(second));
        CHECK(editor.context().selection().size() == 2);
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == steps);
        select(editor, second);
        (void) editor.ok("entity.rename", core::json::object({{"entity", seat}, {"name", "Bucket Seat"}}));
        draw(editor, panel, scope);
        CHECK(shows("Bucket Seat"));
        press("cancel");
        CHECK(record().find("copy_changes") == nullptr);
    }

    TEST_CASE("inspector_panel - Changes uses the displayed copy for one line and both whole-copy actions") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        const auto horn = editor.create_entity("Horn", root);
        const auto tyre = editor.create_entity("Tyre", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        const auto path = editor.project_directory() / "assets/prefabs/car.prefab.json";
        const auto original = editor_test::read_text_file(path);
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", "prefabs/car.prefab.json"}
        }));
        const std::string other(placed.root()["guids"][0].as_string());
        (void) editor.create_entity("Badge", other);
        (void) editor.ok("entity.rename", core::json::object({{"entity", horn}, {"name", "Siren"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", tyre}, {"name", "Spare"}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, root})}}));
        const auto changes = [&](const std::string &guid) {
            const auto info = editor.ok("prefab.changes", core::json::object({{"entity", guid}}));
            return info.root()["overrides"].as_u64();
        };
        const auto steps = editor.context().undo().cursor();
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto press = [&](std::string_view key) {
            const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            REQUIRE_FALSE(button.has(kit::item_state_flags::DISABLED));
            activate(editor, panel, scope, button.id);
            draw(editor, panel, scope);
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        press(inspector_panel::CHANGES_PREFAB_KEY);
        REQUIRE(changes(root) == 2);
        REQUIRE(changes(other) == 1);
        const auto caption = std::ranges::find_if(record().items(), [](const auto &item) {
            return text_of(item) == "Apply changes Car for every copy.";
        });
        REQUIRE(caption != record().items().end());
        SUBCASE("the path precedes the placement rules on hover") {
            scope.set_mouse(caption->bounds.centre(), false);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, panel, scope);
            }
            CHECK(std::ranges::any_of(record().items(), [](const auto &item) {
                return text_of(item).find("prefabs/car.prefab.json\nApply All writes the root name, position, "
                  "rotation, and scale.") != std::string_view::npos;
            }));
            CHECK(editor.context().undo().cursor() == steps);
        }
        SUBCASE("Enter invokes the primary Apply All button") {
            const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find("confirm"));
            CHECK(button.text == kit::colour_token::ACCENT_FILL_TEXT);
            kit_test::key(ImGuiKey_Enter, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Enter, false);
            draw(editor, panel, scope);
            CHECK(changes(root) == 0);
            CHECK(editor.context().undo().cursor() == steps + 1);
            (void) editor.ok("history.undo");
            CHECK(changes(root) == 2);
            CHECK(editor_test::read_text_file(path) == original);
        }
        SUBCASE("Apply and Revert act on one property") {
            press("Apply");
            const auto saved = editor_test::read_text_file(path);
            CHECK((saved.find("Siren") == std::string::npos) != (saved.find("Spare") == std::string::npos));
            CHECK(changes(root) == 1);
            CHECK(editor.context().undo().cursor() == steps + 1);
            press("Revert");
            CHECK(changes(root) == 0);
            CHECK(editor_test::read_text_file(path) == saved);
            CHECK(editor.context().undo().cursor() == steps + 2);
        }
        SUBCASE("Apply All includes both edits") {
            press("confirm");
            const auto saved = editor_test::read_text_file(path);
            CHECK(saved.find("Siren") != std::string::npos);
            CHECK(saved.find("Spare") != std::string::npos);
            CHECK(changes(root) == 0);
            CHECK(editor.context().undo().cursor() == steps + 1);
        }
        SUBCASE("Revert All leaves the file intact") {
            press("alternative");
            CHECK(changes(root) == 0);
            CHECK(editor_test::read_text_file(path) == original);
            CHECK(editor.context().undo().cursor() == steps + 1);
        }
        SUBCASE("a press cannot follow a row into a newer revision") {
            const auto old = CONJURE_REQUIRE_NOT_NULL(record().find("Apply")).id;
            (void) editor.ok("entity.rename", core::json::object({{"entity", horn}, {"name", "Bell"}}));
            activate(editor, panel, scope, old);
            CHECK(changes(root) == 2);
            CHECK(editor_test::read_text_file(path) == original);
            CHECK(editor.context().undo().cursor() == steps + 1);
        }
        SUBCASE("a source edited on disk blocks the whole-copy press") {
            editor_test::write_file_with_folders(path, original + " ");
            press("confirm");
            CHECK(changes(root) == 2);
            CHECK(editor_test::read_text_file(path) == original + " ");
            CHECK(editor.context().undo().cursor() == steps);
        }
        CHECK(changes(other) == 1);
    }

    TEST_CASE("inspector_panel - applying a Wheel change in Car shows how to undo the file edit") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        auto &context = editor.context();
        const auto create = [&](const std::string &name) {
            const auto root = editor.create_entity(name);
            if (name == "Wheel") {
                (void) editor.create_entity("Rim", root);
            }
            const auto made = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", name}}));
            return core::uuid::parse(made.root()["uuid"].as_string()).value();
        };
        const auto wheel = create("Wheel");
        const auto car = create("Car");
        const auto path = editor.project_directory() / "assets/Wheel.prefab.json";
        const auto before = editor_test::read_text_file(path);
        const auto steps = context.undo().cursor();
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        {
            const prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            const auto made = context.dispatcher().execute({"prefab.instantiate", core::json::object({
              {"prefab", wheel.to_string()}
            })});
            CONJURE_REQUIRE_OK(made);
            const auto guid = core::uuid::parse(made->root()["guids"][0].as_string()).value();
            const auto parts = view.scene.tree().children_of(view.scene.find_guid(guid));
            REQUIRE(parts.size() == 1);
            const auto rim = view.scene.guid_of(parts.front()).value().to_string();
            CONJURE_REQUIRE_OK(context.dispatcher().execute({"entity.rename", core::json::object({
              {"entity", rim}, {"name", "Brass"}
            })}));
            view.selection.set(std::array{guid});
            view.selection.rebuild(view.scene);
            rig.refresh();
            const auto cursor = view.history.cursor();
            const auto press = [&](std::string_view key) {
                const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(key));
                REQUIRE_FALSE(button.has(kit::item_state_flags::DISABLED));
                activate(editor, rig.panel, rig.scope, button.id);
                rig.refresh();
            };
            press(inspector_panel::CHANGES_PREFAB_KEY);
            const auto showsNotice = [&] {
                return std::ranges::any_of(record().items(), [](const auto &item) {
                    return text_of(item) == "Applied 'Wheel'. To undo it, choose Back first.";
                });
            };
            CHECK_FALSE(showsNotice());
            SUBCASE("one") {
                press("Apply");
            }
            SUBCASE("all") {
                press("confirm");
            }
            CHECK(showsNotice());
            CHECK(view.history.cursor() == cursor);
            CHECK(editor_test::read_text_file(path).find("Brass") != std::string::npos);
            press("cancel");
        }
        CHECK(context.undo().cursor() == steps + 1);
        protocol_request back = {};
        back.command = "prefab.close";
        back.document = view.token;
        back.args = core::json::object({{"discard", true}});
        const auto reply = context.dispatcher().dispatch(back);
        REQUIRE(reply.has_value());
        REQUIRE(reply->ok);
        CHECK(context.viewed_prefab() == nullptr);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(path) == before);
    }

    TEST_CASE("inspector_panel - a read-only mounted source allows Revert by row and Revert All") {
        core::vfs::memory_file_system vendor = {};
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto original = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", original}, {"path", "prefabs/cell"}}));
        const auto bytes = editor_test::read_text_file(editor.project_directory() / "assets/prefabs/cell.prefab.json");
        constexpr std::string_view FILE_NAME = "parts/cell.prefab.json";
        CONJURE_REQUIRE_OK(vendor.write_file(FILE_NAME, std::as_bytes(std::span(bytes))));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(scene::PREFAB_IMPORTER_ID);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(vendor, "parts/cell.prefab.json.meta", meta));
        CONJURE_REQUIRE_OK(database.add_mount("vendor", "", vendor, true));
        CONJURE_REQUIRE_OK(database.add_file("vendor://parts/cell.prefab.json"));
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(context.engine_context().jobs);
        CONJURE_REQUIRE_OK(database.import(std::array{meta.id}, jobs));
        CONJURE_REQUIRE_OK(context.open_prefab(meta.id));
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab()).writable);
        context.leave_prefab();
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", meta.id.to_string()}}));
        const std::string root(placed.root()["guids"][0].as_string());
        (void) editor.create_entity("Left", root);
        (void) editor.create_entity("Right", root);
        const auto args = core::json::object({{"entity", root}});
        const auto list = editor.ok("prefab.changes", args);
        REQUIRE(list.root()["overrides"].as_u64() == 2);
        for (const auto row : list.root()["changes"]) {
            CHECK_FALSE(row["canApply"].as_bool(true));
            CHECK(row["canRevert"].as_bool());
        }
        const auto steps = context.undo().cursor();
        rig.inspect(root);
        const auto press = [&](std::string_view key) {
            const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            REQUIRE_FALSE(button.has(kit::item_state_flags::DISABLED));
            activate(editor, rig.panel, rig.scope, button.id);
            rig.refresh();
        };
        press(inspector_panel::CHANGES_PREFAB_KEY);
        for (const auto key : {"Apply", "confirm"}) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(record().find(key)).has(kit::item_state_flags::DISABLED));
        }
        CHECK(std::ranges::any_of(record().items(), [](const auto &item) {
            return text_of(item) == "This prefab is read-only. You can still revert changes on this copy.";
        }));
        SUBCASE("the source still has to be current") {
            const auto changed = bytes + " ";
            CONJURE_REQUIRE_OK(vendor.write_file(FILE_NAME, std::as_bytes(std::span(changed))));
            press("Revert");
            press("alternative");
            CHECK(editor.ok("prefab.changes", args).root()["overrides"].as_u64() == 2);
            CHECK(context.undo().cursor() == steps);
        }
        SUBCASE("the file stays untouched") {
            press("Revert");
            CHECK(editor.ok("prefab.changes", args).root()["overrides"].as_u64() == 1);
            CHECK(context.undo().cursor() == steps + 1);
            press("alternative");
            CHECK(editor.ok("prefab.changes", args).root()["overrides"].as_u64(99) == 0);
            CHECK(context.undo().cursor() == steps + 2);
            const auto saved = vendor.read_file(FILE_NAME);
            CONJURE_REQUIRE_OK(saved);
            CHECK(std::ranges::equal(*saved, std::as_bytes(std::span(bytes))));
        }
        SUBCASE("the same source is readable when opening a prefab around it") {
            press("cancel");
            const auto holder = editor.create_entity("Rack");
            (void) editor.ok("prefab.instantiate", core::json::object({
              {"prefab", meta.id.to_string()}, {"parent", holder}
            }));
            const auto made = editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "Rack"}}));
            const auto id = core::uuid::parse(made.root()["uuid"].as_string()).value();
            CONJURE_REQUIRE_OK(context.open_prefab(id));
            const auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
            REQUIRE(view.writable);
            const auto cells = view.scene.tree().children_of(view.root);
            REQUIRE(cells.size() == 1);
            CHECK(view.scene.name_of(cells.front()).view() == "Cell");
            context.leave_prefab();
        }
    }

    TEST_CASE("inspector_panel - narrow Changes and the agent act on the same row and leave the same history") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        const auto light = editor.create_entity("Lamp", root);
        const auto horn = editor.create_entity("Horn", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "Car"}}));
        const auto path = editor.project_directory() / "assets/Car.prefab.json";
        const auto original = editor_test::read_text_file(path);
        (void) editor.ok("entity.rename", core::json::object({{"entity", light}, {"name", "Beam"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", horn}, {"name", "Bell"}}));
        select(editor, root);
        auto &undo = editor.context().undo();
        const auto steps = undo.cursor();
        const auto list = [&] {
            return editor.ok("prefab.changes", core::json::object({{"entity", root}}));
        };
        const auto before = list();
        const auto rows = before.root()["changes"];
        REQUIRE(rows.size() == 2);
        const auto first = rows[0];
        const auto other = rows[1];
        REQUIRE(first["canApply"].as_bool());
        REQUIRE(first["canRevert"].as_bool());
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        constexpr f32 WIDTH = 480.0f;
        imgui_frame_scope scope(math::vec2(WIDTH, 800.0f));
        editor_test::ui_kit uiKit;
        const auto press = [&](std::string_view key) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            REQUIRE_FALSE(item.has(kit::item_state_flags::DISABLED));
            activate(editor, panel, scope, item.id);
            draw(editor, panel, scope);
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        press(inspector_panel::CHANGES_PREFAB_KEY);
        const auto &property = CONJURE_REQUIRE_NOT_NULL(record().find("change"));
        CHECK(text_of(property) == first["property"].as_string());
        const auto &left = CONJURE_REQUIRE_NOT_NULL(record().find("Apply"));
        const auto &right = CONJURE_REQUIRE_NOT_NULL(record().find("Revert"));
        CHECK(left.bounds.max.x <= right.bounds.min.x);
        CHECK(right.bounds.max.x <= WIDTH);
        CHECK(property.bounds.max.x <= left.bounds.min.x);
        const auto &confirm = CONJURE_REQUIRE_NOT_NULL(record().find("confirm"));
        CHECK(confirm.bounds.max.x <= WIDTH);
        CHECK(confirm.bounds.min.y > left.bounds.max.y);
        bool publish = false;
        SUBCASE("Apply") {
            publish = true;
        }
        SUBCASE("Revert") {}
        press(publish ? "Apply" : "Revert");
        press("cancel");
        const auto after = editor_test::read_text_file(path);
        CHECK((after != original) == publish);
        const auto check = [&] {
            const auto current = list();
            const auto remaining = current.root()["changes"];
            REQUIRE(remaining.size() == 1);
            CHECK(remaining[0]["key"].as_string() == other["key"].as_string());
            CHECK(remaining[0]["copy"].as_string() == other["copy"].as_string());
            CHECK(undo.cursor() == steps + 1);
            CHECK(editor_test::read_text_file(path) == after);
        };
        check();
        (void) editor.ok("history.undo");
        REQUIRE(undo.cursor() == steps);
        REQUIRE(editor_test::read_text_file(path) == original);
        REQUIRE(list().root()["changes"].size() == 2);
        const auto args = core::json::object({{"entity", root}, {"change", first["key"]}});
        (void) editor.ok(publish ? "prefab.apply" : "prefab.revert", args);
        check();
    }

    TEST_CASE("inspector_panel - placement alone offers just a single Revert of the position") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        move_to(editor, root, 7.0f, 0.0f, 0.0f);
        select(editor, root);
        const auto steps = editor.context().undo().cursor();
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY)).id);
        draw(editor, panel, scope);
        for (const auto key : {"Apply", "confirm", "alternative"}) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(record().find(key)).has(kit::item_state_flags::DISABLED));
        }
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find("Revert"));
        REQUIRE_FALSE(button.has(kit::item_state_flags::DISABLED));
        activate(editor, panel, scope, button.id);
        CHECK(position_of(editor, root).root()[0].as_f32() == doctest::Approx(0.0f));
        CHECK(editor.context().undo().cursor() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, root).root()[0].as_f32() == doctest::Approx(7.0f));
    }

    TEST_CASE("inspector_panel - Escape leaves Changes without touching the level or either prefab depth") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        auto &context = editor.context();
        const auto make = [&](const std::string &root, std::string_view name) {
            const auto result = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", name}}));
            return core::uuid::parse(result.root()["uuid"].as_string()).value();
        };
        const auto containing = [&](const core::uuid &child, const std::string &name) {
            const auto root = editor.create_entity(name);
            (void) editor.ok("prefab.instantiate", core::json::object({
              {"prefab", child.to_string()}, {"parent", root}
            }));
            return make(root, name);
        };
        const auto original = editor.create_entity("Wheel");
        const auto wheel = make(original, "Wheel");
        const auto car = containing(wheel, "Car");
        const auto garage = containing(car, "Garage");
        const auto path = editor.project_directory() / "assets/Wheel.prefab.json";
        const auto before = editor_test::read_text_file(path);
        const auto steps = context.undo().cursor();
        const auto cancel = [&](const core::uuid &root) {
            const auto args = core::json::object({{"entity", root.to_string()}});
            CONJURE_REQUIRE_OK(context.dispatcher().execute({"entity.create", core::json::object({
              {"name", "Rim"}, {"parent", root.to_string()}
            })}));
            context.selection().set(std::array{root});
            context.selection().rebuild(context.scene());
            const auto cursor = context.undo().cursor();
            const auto revision = context.revision();
            rig.refresh();
            const auto &show = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY));
            activate(editor, rig.panel, rig.scope, show.id);
            rig.refresh();
            REQUIRE(record().find("copy_changes") != nullptr);
            REQUIRE(record().find("Apply") != nullptr);
            kit_test::key(ImGuiKey_Escape, true);
            draw(editor, rig.panel, rig.scope);
            kit_test::key(ImGuiKey_Escape, false);
            rig.refresh();
            CHECK(record().find("copy_changes") == nullptr);
            CHECK(context.undo().cursor() == cursor);
            CHECK(context.revision() == revision);
            CHECK(context.selection().primary() == root);
            const auto after = context.dispatcher().execute({"prefab.changes", args});
            CONJURE_REQUIRE_OK(after);
            CHECK(after->root()["overrides"].as_u64() == 1);
            CHECK(editor_test::read_text_file(path) == before);
        };
        SUBCASE("scene") {
            cancel(uuid_of(original));
            CHECK(context.undo().cursor() == steps + 1);
        }
        SUBCASE("Wheel inside Car") {
            bool parked = false;
            SUBCASE("one level") {}
            SUBCASE("two levels") {
                CONJURE_REQUIRE_OK(context.open_prefab(garage));
                parked = true;
            }
            CONJURE_REQUIRE_OK(context.open_prefab(car));
            auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
            {
                const prefab_target target(context, view.address());
                REQUIRE(static_cast<bool>(target));
                const auto parts = view.scene.tree().children_of(view.root);
                REQUIRE(parts.size() == 1);
                cancel(view.scene.guid_of(parts.front()).value());
            }
            CHECK(context.prefab_depth() == (parked ? 2U : 1U));
            CHECK(view.history.cursor() == 1);
            CHECK(view.dirty);
            CHECK(context.undo().cursor() == steps);
        }
    }

    TEST_CASE("inspector_panel - Changes separates identical copy paths and expands both values together") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", "prefabs/car.prefab.json"}, {"name", "Car"}, {"count", 2},
          {"guids", core::json::array({"f514cb62-feaf-40b3-a663-277eff5c2aa1", "f514cb62-feaf-40b3-a663-277eff5c2aa2"})}
        }));
        const auto copies = placed.root()["guids"];
        const std::string last(copies[1].as_string());
        move_to(editor, last, 4.0f, 5.0f, 6.0f);
        (void) editor.ok("selection.set", core::json::object({{"entities", copies}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        const auto press = [&](std::string_view key) {
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(key)).id);
            draw(editor, panel, scope);
        };
        press(inspector_panel::CHANGES_PREFAB_KEY);
        const auto vectors = [] {
            return std::ranges::count_if(record().items(), [](const auto &item) {
                return item.kind == kit::widget_kind::LABEL && text_of(item).ends_with("] m");
            });
        };
        CHECK(vectors() == 2);
        press("change");
        CHECK(vectors() == 4);
        press("change");
        CHECK(vectors() == 2);
        press("copy");
        for (const auto suffix : {" / Car (1)", " / Car (2)"}) {
            CHECK(std::ranges::any_of(record().items(), [suffix](const auto &item) {
                return item.kind == kit::widget_kind::LIST_ROW && text_of(item).ends_with(suffix);
            }));
        }
    }

    TEST_CASE("inspector_panel - a tooltip in Changes adds to what its cell shows, and never repeats it") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        move_to(editor, root, 1.2345678f, 0.0f, 0.0f);
        (void) editor.ok("entity.create", core::json::object({{"name", "Mirror"}, {"parent", root}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({root})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY)).id);
        draw(editor, panel, scope);
        // What the tooltip says over the part of the window that shows 'text': "" for none.
        const auto hint_over = [&](std::string_view text) {
            CAPTURE(text);
            const auto items = record().items();
            const auto found = std::ranges::find_if(items, [&](const auto &item) {
                return text_of(item).ends_with(text);
            });
            REQUIRE(found != std::ranges::end(items));
            const auto at = found->bounds.centre();
            scope.set_mouse({std::floor(at.x), std::floor(at.y)}, false);
            for (i32 i = 0; i < 60; ++i) {
                draw(editor, panel, scope);
            }
            std::string hint = {};
            for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                if ((window->Flags & ImGuiWindowFlags_Tooltip) == 0 || !window->Active) {
                    continue;
                }
                const ImRect whole = window->Rect();
                for (const auto &item : record().items()) {
                    const auto middle = item.bounds.centre();
                    if (item.role == kit::type_role::CAPTION && whole.Contains(ImVec2(middle.x, middle.y))) {
                        hint = text_of(item);
                    }
                }
            }
            scope.set_mouse({-10.0f, -10.0f}, false);
            draw(editor, panel, scope);
            return hint;
        };
        CHECK(hint_over("[1.235, 0, 0] m") == "Exact value: [1.2345678, 0, 0] m");
        CHECK(hint_over("[0, 0, 0] m").empty());
        CHECK(hint_over("Mirror") == "Car / Mirror");
        CHECK(hint_over("Added").empty());
        CHECK(hint_over(" / Car") == "assets/prefabs/car.prefab.json");
    }

    TEST_CASE("inspector_panel - Changes scrolls a thousand additions with the actions outside the list") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        (void) editor.ok("entity.create_many", core::json::object({
          {"parent", root}, {"nameFormat", "Part {i}"}, {"count", 1000}
        }));
        select(editor, root);
        const auto list = editor.ok("prefab.changes", core::json::object({{"entity", root}}));
        REQUIRE(list.root()["overrides"].as_u64() == 1000);
        const auto rows = list.root()["changes"];
        REQUIRE(rows.size() >= 1000);
        const auto start = rows[0]["property"].as_string();
        const auto end = rows[rows.size() - 1]["property"].as_string();
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY));
        activate(editor, panel, scope, button.id);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto visible = [&] {
            std::vector<std::string> names = {};
            for (const auto &item : record().items()) {
                if (record().key_of(item) == "change") {
                    names.emplace_back(text_of(item));
                }
            }
            REQUIRE_FALSE(names.empty());
            CHECK(names.size() <= 12);
            return names;
        };
        const auto top = visible();
        CHECK(top.front() == start);
        const auto closeAt = CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).bounds.min.y;
        const auto &box = CONJURE_REQUIRE_NOT_NULL(record().find("lines"));
        ImGuiWindow *child = nullptr;
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == box.id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                child = window;
            }
        }
        REQUIRE(child != nullptr);
        ImGui::SetScrollY(child, 100000.0f);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto bottom = visible();
        CHECK(bottom.back() == end);
        CHECK(bottom.front() != start);
        CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("cancel")).bounds.min.y == doctest::Approx(closeAt));
    }

    TEST_CASE("inspector_panel - Changes discards stale values during a reload even without a scene edit") {
        editor_test::headless_editor editor = {};
        editor_test::reload_prefab fixture(editor);
        (void) editor.create_entity("Local child", fixture.root);
        select(editor, fixture.root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY));
        activate(editor, panel, scope, button.id);
        draw(editor, panel, scope);
        REQUIRE(record().find("change") != nullptr);
        const auto revision = editor.context().revision();
        fixture.begin_rebuild();
        draw(editor, panel, scope);
        CHECK(record().find("change") == nullptr);
        CHECK(std::ranges::any_of(record().items(), [](const auto &item) {
            return text_of(item).starts_with("The prefab is incomplete.");
        }));
        fixture.finish_rebuild();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(record().find("change") != nullptr);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE("inspector_panel - a narrow Inspector gives Changes... a line of its own, and cuts no label") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        (void) editor.ok("prefab.create", core::json::object({
          {"entity", root}, {"path", "assets://Car.prefab.json"}
        }));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto bounds_at = [&](f32 width) {
            draw(editor, panel, scope, ImVec2(width, 1800.0f));
            draw(editor, panel, scope, ImVec2(width, 1800.0f));
            std::vector<kit::rect> found = {};
            for (const auto key : {inspector_panel::CHANGES_PREFAB_KEY, inspector_panel::REVERT_PREFAB_KEY,
              inspector_panel::APPLY_PREFAB_KEY}) {
                found.push_back(CONJURE_REQUIRE_NOT_NULL(record().find(key)).bounds);
            }
            found.push_back(CONJURE_REQUIRE_NOT_NULL(record().find("prefab")).bounds);
            // What follows the header keeps clear of it.
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::SECTION) {
                    CHECK(item.bounds.min.y >= found[2].max.y);
                }
            }
            return found;
        };
        const auto wide = bounds_at(440.0f);
        CHECK(wide[0].min.y == wide[1].min.y);
        CHECK(wide[1].min.y == wide[2].min.y);
        CHECK(wide[0].width() == doctest::Approx(wide[1].width()));
        CHECK(wide[1].width() == doctest::Approx(wide[2].width()));
        CHECK(wide[0].max.x < wide[1].min.x);
        CHECK(wide[1].max.x < wide[2].min.x);
        const auto narrow = bounds_at(200.0f);
        CHECK(narrow[0].max.y < narrow[1].min.y);
        CHECK(narrow[1].min.y == narrow[2].min.y);
        CHECK(narrow[0].min.x == narrow[1].min.x);
        CHECK(narrow[0].max.x == narrow[2].max.x);
        CHECK(narrow[1].max.x < narrow[2].min.x);
        CHECK(narrow[0].width() == doctest::Approx(narrow[3].width()));
        CHECK(narrow[1].width() == doctest::Approx(narrow[2].width()));
    }

    TEST_CASE("inspector_panel - a prefab instance's root shows its banner with Revert and Apply") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const std::string plain = editor.create_entity("Plain");
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        select(editor, plain);
        draw(editor, panel, scope);
        CHECK(record().find("prefab") == nullptr);
        CHECK(record().find(inspector_panel::APPLY_PREFAB_KEY) == nullptr);

        select(editor, root);
        draw(editor, panel, scope);
        const kit::record_item *banner = record().find("prefab");
        REQUIRE(banner != nullptr);
        CHECK(banner->kind == kit::widget_kind::OVERLAY);
        CHECK(banner->fill == kit::colour_token::PREFAB_SOFT);
        // Its spans: the word and the prefab's path, its folder and name without the extension, in the prefab's own
        // colour (one hue in the banner, 3.16.12); no override count while the instance is as its prefab has it.
        const kit::record_item *word = inside(kit::widget_kind::LABEL, banner->bounds, 0);
        const kit::record_item *path = inside(kit::widget_kind::LABEL, banner->bounds, 1);
        REQUIRE(word != nullptr);
        REQUIRE(path != nullptr);
        CHECK(text_of(*word) == "Prefab");
        CHECK(text_of(*path) == "prefabs/cell");
        CHECK(path->text == kit::colour_token::PREFAB);
        CHECK(path->role == kit::type_role::MONO);
        CHECK(inside(kit::widget_kind::LABEL, banner->bounds, 2) == nullptr);
        // Opening belongs in Assets. Inspect the changes to the left of the two actions.
        CHECK(record().find("prefab_open") == nullptr);
        const kit::record_item *revert = record().find(inspector_panel::REVERT_PREFAB_KEY);
        const kit::record_item *apply = record().find(inspector_panel::APPLY_PREFAB_KEY);
        REQUIRE(revert != nullptr);
        REQUIRE(apply != nullptr);
        CHECK(text_of(*revert) == "Revert");
        CHECK(text_of(*apply) == "Apply");
        CHECK(apply->bounds.min.y >= banner->bounds.max.y);
        CHECK(revert->bounds.min.y == doctest::Approx(apply->bounds.min.y));
        CHECK(revert->bounds.max.x < apply->bounds.min.x);
        CHECK(revert->bounds.width() == doctest::Approx(apply->bounds.width()));
        const auto &changes = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::CHANGES_PREFAB_KEY));
        CHECK(text_of(changes) == "Changes...");
        CHECK(changes.bounds.min.x == doctest::Approx(banner->bounds.min.x));
        CHECK(changes.bounds.min.y == doctest::Approx(revert->bounds.min.y));
        CHECK(changes.bounds.width() == doctest::Approx(revert->bounds.width()));
        CHECK(changes.bounds.max.x < revert->bounds.min.x);
        CHECK(apply->bounds.max.x == doctest::Approx(banner->bounds.max.x));
        // An untouched copy has nothing to revert or apply.
        CHECK(revert->has(kit::item_state_flags::DISABLED));
        CHECK(apply->has(kit::item_state_flags::DISABLED));

        (void) editor.ok("entity.rename", core::json::object({{"entity", root}, {"name", "Renamed cell"}}));
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        const std::string before = editor_test::read_text_file(file);
        CHECK(before.find("Renamed cell") == std::string::npos);
        activate(editor, panel, scope, apply->id);
        CHECK(editor_test::read_text_file(file).find("Renamed cell") != std::string::npos);
    }

    TEST_CASE("inspector_panel - Apply ignores placement but accepts root name rotation and scale") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Wheel");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "wheel"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        select(editor, root);
        const auto check = [&](bool enabled) {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto &apply = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::APPLY_PREFAB_KEY));
            CHECK(apply.has(kit::item_state_flags::DISABLED) == !enabled);
            const auto &revert = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REVERT_PREFAB_KEY));
            CHECK(revert.has(kit::item_state_flags::DISABLED));
        };
        check(false);
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::APPLY_PREFAB_KEY));
        scope.set_mouse(button.bounds.centre(), false);
        for (int frame = 0; frame < 60; ++frame) {
            draw(editor, panel, scope);
        }
        CHECK(std::ranges::any_of(record().items(), [](const auto &row) {
            return text_of(row) == "Nothing to apply: the instance is as its prefab has it";
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", root}, {"position", core::json::array({4, 1, 3})},
        }));
        check(false);
        SUBCASE("scale") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", root}, {"scale", core::json::array({2, 3, 4})},
            }));
        }
        SUBCASE("rotation") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", root}, {"rotation", core::json::array({0, 0, 1, 0})},
            }));
        }
        SUBCASE("name") {
            (void) editor.ok("entity.rename", core::json::object({{"entity", root}, {"name", "Front"}}));
        }
        check(true);
        (void) editor.ok("history.undo");
        check(false);
    }

    TEST_CASE("inspector_panel - an Apply too large to undo asks, and nothing is said below its button") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", root}, {"name", "Renamed cell"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        select(editor, root);
        draw(editor, panel, scope);
        editor.context().undo().set_byte_budget(1);
        editor.context().set_unrecorded_prompt_enabled(true);
        const kit::record_item *apply = record().find(inspector_panel::APPLY_PREFAB_KEY);
        REQUIRE(apply != nullptr);
        activate(editor, panel, scope, apply->id);
        REQUIRE(editor_test::pump_until(editor, [&] {
            draw(editor, panel, scope);
            return editor.context().unrecorded_prompt().has_value();
        }));
        draw(editor, panel, scope);
        for (const kit::record_item &item : record().items()) {
            const bool isProblem = item.kind == kit::widget_kind::LABEL && item.text == kit::colour_token::ERR;
            CHECK_MESSAGE(!isProblem, text_of(item));
        }
        const std::filesystem::path file = editor.project_directory() / "assets" / "prefabs" / "cell.prefab.json";
        CHECK(editor_test::read_text_file(file).find("Renamed cell") == std::string::npos);
    }

    TEST_CASE("inspector_panel - applies a prefab inside another one, and says below Apply why one was not applied") {
        editor_test::headless_editor editor = {};
        const testing::log_capture logs = {};
        const std::string source = editor.create_entity("Wheel");
        const std::string wheel = std::string(editor.ok(
          "prefab.create",
          core::json::object({{"entity", source}, {"path", "wheel"}})
        ).root()["uuid"].as_string());
        const std::string car = editor.create_entity("Car");
        const std::string inCar = std::string(editor.ok(
          "prefab.instantiate",
          core::json::object({{"prefab", wheel}, {"parent", car}})
        ).root()["guids"][0].as_string());
        const std::string carPrefab = std::string(editor.ok(
          "prefab.create", core::json::object({{"entity", car}, {"path", "car"}})
        ).root()["uuid"].as_string());
        // The wheel that stands by itself gets a car below it. The car holds the wheel, so this wheel can't be
        // applied: the wheel would hold itself.
        (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", carPrefab}, {"parent", source}}));
        const std::string &nested = source;
        (void) editor.ok("scene.save");
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        // The lines in the error colour between the buttons and the end of the entity block.
        const auto problem = [&] {
            std::string text = {};
            const kit::record_item *block = record().find(inspector_panel::ENTITY_BLOCK_KEY);
            const kit::record_item *apply = record().find(inspector_panel::APPLY_PREFAB_KEY);
            REQUIRE(block != nullptr);
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::LABEL && item.text == kit::colour_token::ERR && apply != nullptr) {
                    CHECK(item.bounds.min.y >= apply->bounds.max.y);
                    CHECK(item.bounds.max.y <= block->bounds.max.y);
                    CHECK(item.bounds.max.x <= block->bounds.max.x);
                    text += (text.empty() ? "" : " ") + std::string(text_of(item));
                }
            }
            return text;
        };
        const auto press = [&] {
            const kit::record_item *apply = record().find(inspector_panel::APPLY_PREFAB_KEY);
            REQUIRE(apply != nullptr);
            activate(editor, panel, scope, apply->id);
        };
        // A wheel inside a car's copy is applied like any other: no line.
        (void) editor.ok("component.add", core::json::object({{"entity", inCar}, {"type", "sprite"}}));
        select(editor, inCar);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(problem().empty());
        const usize steps = editor.context().undo().size();
        press();
        REQUIRE(editor_test::pump_until(editor, [&] {
            draw(editor, panel, scope);
            return editor.context().undo().size() == steps + 1;
        }));
        draw(editor, panel, scope);
        CHECK(problem().empty());
        CHECK(logs.messages(core::log_level::WARN).empty());

        select(editor, nested);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(problem().empty());
        press();
        REQUIRE(editor_test::pump_until(editor, [&] {
            draw(editor, panel, scope);
            return !problem().empty();
        }));
        const std::string refusal = problem();
        CHECK_MESSAGE(refusal.find("'car' already contains 'wheel', so 'wheel' cannot contain 'car'.") == 0, refusal);
        CHECK_MESSAGE(refusal.ends_with("Take 'car' out of 'wheel' first."), refusal);
        CHECK(logs.messages(core::log_level::WARN).size() == 1);
        draw(editor, panel, scope);
        CHECK(problem() == refusal);

        SUBCASE("another entity selected and back") {
            select(editor, inCar);
            draw(editor, panel, scope);
            CHECK(problem().empty());
            select(editor, nested);
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
        SUBCASE("nothing selected and back") {
            (void) editor.ok("selection.clear");
            draw(editor, panel, scope);
            select(editor, nested);
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
        SUBCASE("pressed again on the same entity") {
            // An Apply reads the prefab's file and waits for nothing, so the new answer takes the line's place.
            press();
            CHECK(editor_test::pump_until(editor, [&] {
                draw(editor, panel, scope);
                return logs.messages(core::log_level::WARN).size() == 2;
            }));
            draw(editor, panel, scope);
            CHECK(problem() == refusal);
        }
        SUBCASE("the scene opened again, in which the entity has the same id") {
            (void) editor.ok("scene.open", core::json::object({
              {"path", editor.context().scene_path()}, {"discard", true}
            }));
            select(editor, nested);
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
        SUBCASE("play started and stopped") {
            (void) editor.ok("play.start");
            draw(editor, panel, scope);
            CHECK(problem().empty());
            press();
            CHECK(editor_test::pump_until(editor, [&] {
                draw(editor, panel, scope);
                return !problem().empty();
            }));
            (void) editor.ok("play.stop");
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
        SUBCASE("the scene changed") {
            (void) editor.ok("entity.rename", core::json::object({{"entity", nested}, {"name", "Other"}}));
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
        SUBCASE("an Apply that works") {
            select(editor, inCar);
            draw(editor, panel, scope);
            press();
            editor.pump(3);
            draw(editor, panel, scope);
            CHECK(problem().empty());
        }
    }

    /*-----------------------------------------------------------------------*/
    // Pins (D16)

    TEST_CASE("inspector_panel - shows no pin and no change dot while editing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(panel.fields_marked() == 0);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK(record().count(kit::widget_kind::PIN_TOGGLE) == 0);
        CHECK(record().count(kit::widget_kind::DOT) == 0);
        CHECK(entity_pin() == 0);
        CHECK(pins(editor).empty());
    }

    TEST_CASE("inspector_panel - the entity, component and field pins pin and unpin through the play controller") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(panel.fields_marked() > 0);
        REQUIRE(entity_pin() != 0);
        REQUIRE(header_pin(TRANSFORM) != 0);
        // editor UX round 2, item 14: no pin on an unpinned row (no right-side pins); an Alt + left click pins it.
        REQUIRE(row_in(TRANSFORM, "/position") != nullptr);
        CHECK(row_pin(TRANSFORM, "/position") == 0);
        const u64 revision = editor.context().revision();
        editor.clear_events();

        SUBCASE("the entity") {
            activate(editor, panel, scope, entity_pin());
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].entity == uuid_of(guid));
            CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
            CHECK_FALSE(pins(editor)[0].children);
            CHECK(pins(editor)[0].clientId == 0);
            // The Entity button is lit in the persist tone, its pin filled.
            const kit::record_item *button = record().find(inspector_panel::ENTITY_PIN_KEY);
            REQUIRE(button != nullptr);
            CHECK(button->line == kit::colour_token::PERSIST);
            // What the entity pin keeps, the component pin cannot pin or unpin on its own.
            activate(editor, panel, scope, header_pin(TRANSFORM));
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
            activate(editor, panel, scope, entity_pin());
            CHECK(pins(editor).empty());
        }
        SUBCASE("a component") {
            activate(editor, panel, scope, header_pin(TRANSFORM));
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::COMPONENT);
            CHECK(pins(editor)[0].component == TRANSFORM);
            CHECK(pins(editor)[0].path.empty());
            activate(editor, panel, scope, header_pin(TRANSFORM));
            CHECK(pins(editor).empty());
        }
        SUBCASE("a field") {
            // editor UX round 2, item 14d: an Alt + left click on the row pins it.
            alt_click_row(editor, panel, scope, TRANSFORM, "/position");
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::FIELD);
            CHECK(pins(editor)[0].component == TRANSFORM);
            CHECK(pins(editor)[0].path == POSITION_PATH);
            CHECK(pins(editor)[0].pointer == "/position");
            // A component pin replaces the field pin inside it.
            activate(editor, panel, scope, header_pin(TRANSFORM));
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::COMPONENT);
            activate(editor, panel, scope, header_pin(TRANSFORM));
            alt_click_row(editor, panel, scope, TRANSFORM, "/position");
            REQUIRE(pins(editor).size() == 1);
            // The pinned row's status pin unpins it.
            activate(editor, panel, scope, row_pin(TRANSFORM, "/position"));
            CHECK(pins(editor).empty());
        }
        // Pins are UI state: announced, never a scene edit.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.saw_event("persist.changed"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - field pins pin nested members and list elements by their property path") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        // Lists draw closed: open both, so their elements and their pins are drawn.
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages")->id);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/weights")->id);

        const std::string toneLow = "test.inspector_mixer.tone.low";
        const std::string stage = "test.inspector_mixer.stages[1]";
        const std::string stageHigh = "test.inspector_mixer.stages[1].high";
        const std::string weight = "test.inspector_mixer.weights[2]";
        // editor UX round 2, item 14d: each row pinned by an Alt + left click.
        alt_click_row(editor, panel, scope, MIXER, "/tone/low");
        alt_click_row(editor, panel, scope, MIXER, "/stages/1/high");
        alt_click_row(editor, panel, scope, MIXER, "/weights/2");
        REQUIRE(pins(editor).size() == 3);
        CHECK(pins(editor)[0].path == toneLow);
        CHECK(pins(editor)[0].pointer == "/tone/low");
        CHECK(pins(editor)[1].path == stageHigh);
        CHECK(pins(editor)[1].pointer == "/stages/1/high");
        CHECK(pins(editor)[2].path == weight);
        CHECK(pins(editor)[2].pointer == "/weights/2");
        for (const persist_entry &entry : pins(editor)) {
            CHECK(entry.scope == persist_scope::FIELD);
            CHECK(entry.component == MIXER);
        }
        // The element's own pin (a struct in a list, on its group's row) pins the element, which covers the member.
        const kit::record_item *element = in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages/1");
        REQUIRE(element != nullptr);
        const kit::record_item *elementPin = inside(kit::widget_kind::PIN_TOGGLE, element->bounds);
        REQUIRE(elementPin != nullptr);
        activate(editor, panel, scope, elementPin->id);
        REQUIRE(pins(editor).size() == 3);
        CHECK(pins(editor)[2].path == stage);
        CHECK(pins(editor)[2].pointer == "/stages/1");
        // A pin covered by the element's waits: it neither pins nor unpins (its status pin, nor an Alt + left click).
        activate(editor, panel, scope, row_pin(MIXER, "/stages/1/high"));
        CHECK(pins(editor).size() == 3);
        alt_click_row(editor, panel, scope, MIXER, "/stages/1/high");
        CHECK(pins(editor).size() == 3);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a pin on an entity created during play pins the whole entity and says so") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        select(editor, spawned);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        bool noted = false;
        for (const kit::record_item &item : record().items()) {
            noted = noted || text_of(item) == "Created during play: a pin keeps the whole entity.";
        }
        CHECK(noted);
        // editor UX round 2, item 14d: the field pinned by an Alt + left click.
        alt_click_row(editor, panel, scope, TRANSFORM, "/position");
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
        CHECK(pins(editor)[0].entity == uuid_of(spawned));
        // The entity pin keeps every field: they show the persisted mark.
        draw(editor, panel, scope);
        CHECK(field_line(TRANSFORM, "/position") == kit::colour_token::PERSIST);
        CHECK(field_line(TRANSFORM, "/scale") == kit::colour_token::PERSIST);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - the Entity pin menu stays with the object that opened it") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        select(editor, first);
        (void) editor.ok("play.start");
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ENTITY_PIN_KEY));
        right_click(editor, panel, scope, centre_of(button));
        REQUIRE(record().find(inspector_panel::PIN_WITH_CHILDREN_ITEM) != nullptr);
        select(editor, second);
        draw(editor, panel, scope);
        CHECK(record().find(inspector_panel::PIN_WITH_CHILDREN_ITEM) == nullptr);
        CHECK(pins(editor).empty());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - the Entity pin's menu pins with children, unpins the entity or all on it") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok("component.add", core::json::object({{"entity", parent}, {"type", "sprite"}}));
        select(editor, parent);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto open_menu = [&]() {
            const kit::record_item *button = record().find(inspector_panel::ENTITY_PIN_KEY);
            REQUIRE(button != nullptr);
            right_click(editor, panel, scope, centre_of(*button));
            REQUIRE(record().find(inspector_panel::PIN_WITH_CHILDREN_ITEM) != nullptr);
        };

        SUBCASE("pin with children, which covers the child's pins") {
            open_menu();
            click_menu_item(editor, panel, scope, inspector_panel::PIN_WITH_CHILDREN_ITEM);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].entity == uuid_of(parent));
            CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
            CHECK(pins(editor)[0].children);
            CHECK(pins(editor)[0].clientId == 0);
            // The parent's pin keeps the child: the child's pins neither pin nor unpin.
            select(editor, child);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            activate(editor, panel, scope, entity_pin());
            activate(editor, panel, scope, header_pin(TRANSFORM));
            activate(editor, panel, scope, row_pin(TRANSFORM, "/position"));
            // editor UX round 2, item 14d: nor does an Alt + left click on a row.
            alt_click_row(editor, panel, scope, TRANSFORM, "/position");
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].entity == uuid_of(parent));
            // Its menu cannot pin it with children either.
            open_menu();
            click_menu_item(editor, panel, scope, inspector_panel::PIN_WITH_CHILDREN_ITEM);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].entity == uuid_of(parent));
        }
        SUBCASE("unpin entity removes the entity pin") {
            activate(editor, panel, scope, entity_pin());
            REQUIRE(pins(editor).size() == 1);
            open_menu();
            click_menu_item(editor, panel, scope, inspector_panel::UNPIN_ENTITY_ITEM);
            CHECK(pins(editor).empty());
        }
        SUBCASE("unpin entity does nothing without an entity pin") {
            // editor UX round 2, item 14d: the field pinned by an Alt + left click.
            alt_click_row(editor, panel, scope, TRANSFORM, "/position");
            REQUIRE(pins(editor).size() == 1);
            open_menu();
            click_menu_item(editor, panel, scope, inspector_panel::UNPIN_ENTITY_ITEM);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        }
        SUBCASE("unpin everything on it removes field and component pins too") {
            // editor UX round 2, item 14d: the field pinned by an Alt + left click.
            alt_click_row(editor, panel, scope, TRANSFORM, "/position");
            activate(editor, panel, scope, header_pin(SPRITE));
            REQUIRE(pins(editor).size() == 2);
            open_menu();
            click_menu_item(editor, panel, scope, inspector_panel::UNPIN_ALL_ITEM);
            CHECK(pins(editor).empty());
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - regression - #331 a covered entity pin shows the arrow, never presses, has its menu") {
        // A wider pin keeps the child: its entity pin changes only through that pin, so a left click on it does
        // nothing and the pointer says so with the arrow, as a covered pin_toggle does. Its menu still opens.
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        select(editor, parent);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto pin_centre = []() {
            const kit::record_item &pin = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ENTITY_PIN_KEY));
            return centre_of(pin);
        };
        const auto pointer_on_pin = [&]() {
            scope.set_mouse(pin_centre(), false);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            return ImGui::GetMouseCursor();
        };
        // The parent's own pin acts on a click: the hand.
        CHECK(pointer_on_pin() == ImGuiMouseCursor_Hand);
        right_click(editor, panel, scope, pin_centre());
        click_menu_item(editor, panel, scope, inspector_panel::PIN_WITH_CHILDREN_ITEM);
        REQUIRE(pins(editor).size() == 1);
        REQUIRE(pins(editor)[0].children);

        select(editor, child);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item &covered = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ENTITY_PIN_KEY));
        REQUIRE(text_of(covered).find("wider pin") != std::string_view::npos);
        CHECK(pointer_on_pin() == ImGuiMouseCursor_Arrow);
        // Pressed and released by the mouse: nothing pinned or unpinned, the pointer still the arrow.
        scope.set_mouse(pin_centre(), true);
        draw(editor, panel, scope);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        scope.set_mouse(pin_centre(), false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].entity == uuid_of(parent));
        CHECK(pins(editor)[0].children);
        // A right click still opens its menu.
        right_click(editor, panel, scope, pin_centre());
        CHECK(record().find(inspector_panel::UNPIN_ALL_ITEM) != nullptr);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - regression - #331 a covered entity pin keeps its rest fill hovered and held") {
        // A click on a covered pin never acts, so it never steps, as a covered pin_toggle's fill does not: its rest
        // fill hovered and held. The pin that acts steps (here the parent's, pinned with its children).
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        select(editor, parent);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto pin = []() -> const kit::record_item & {
            return CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ENTITY_PIN_KEY));
        };
        const auto fill_with_mouse = [&](bool down) {
            scope.set_mouse(centre_of(pin()), down);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            return pin().fill;
        };
        right_click(editor, panel, scope, centre_of(pin()));
        click_menu_item(editor, panel, scope, inspector_panel::PIN_WITH_CHILDREN_ITEM);
        REQUIRE(pins(editor).size() == 1);
        // The parent's own pin, pinned: its rest fill, then its hovered one under the pointer.
        scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(pin().fill == kit::colour_token::PERSIST_SOFT);
        CHECK(fill_with_mouse(false) == kit::colour_token::PERSIST_HOVERED);

        select(editor, child);
        scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(text_of(pin()).find("wider pin") != std::string_view::npos);
        CHECK(pin().fill == kit::colour_token::PERSIST_SOFT);
        CHECK(fill_with_mouse(false) == kit::colour_token::PERSIST_SOFT);
        CHECK(pin().has(kit::item_state_flags::HOVERED));
        CHECK(fill_with_mouse(true) == kit::colour_token::PERSIST_SOFT);
        CHECK(pin().has(kit::item_state_flags::HELD));
        (void) fill_with_mouse(false);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].entity == uuid_of(parent));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - a disabled item of the Inspector's menus never acts, even when activated by id") {
        // ImGui presses a disabled menu item on an activation by id (a navigation cursor left on it when it became
        // disabled). The transform's Remove is disabled for good: pressed, it sent component.remove, which refuses the
        // transform with a WARN.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Kept");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // A right click on a section's header opens its menu: Remove reaches an enabled item, and the sprite goes.
        REQUIRE(has_component(editor, guid, SPRITE));
        right_click(editor, panel, scope, centre_of(*section_of(SPRITE)));
        check_section_menu(false);
        const kit::record_item *remove = record().find(inspector_panel::REMOVE_ITEM);
        REQUIRE(remove != nullptr);
        activate(editor, panel, scope, remove->id);
        CHECK_FALSE(has_component(editor, guid, SPRITE));
        const u64 revision = editor.context().revision();
        {
            const testing::log_capture logs;
            right_click(editor, panel, scope, centre_of(*section_of(TRANSFORM)));
            const kit::record_item *disabled = record().find(inspector_panel::REMOVE_ITEM);
            REQUIRE(disabled != nullptr);
            CHECK(disabled->has(kit::item_state_flags::DISABLED));
            activate(editor, panel, scope, disabled->id);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(editor.context().revision() == revision);
        CHECK(has_component(editor, guid, TRANSFORM));
    }

    TEST_CASE("inspector_panel - selecting another sprite by command closes the first sprite's Remove menu") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        for (const auto &guid : {first, second}) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        }
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        right_click(editor, panel, scope, centre_of(CONJURE_REQUIRE_NOT_NULL(section_of(SPRITE))));
        REQUIRE(menu_item(inspector_panel::REMOVE_ITEM) != nullptr);
        select(editor, second);
        draw(editor, panel, scope);
        REQUIRE(section_of(SPRITE) != nullptr);
        CHECK(menu_item(inspector_panel::REMOVE_ITEM) == nullptr);
        CHECK(has_component(editor, first, SPRITE));
        CHECK(has_component(editor, second, SPRITE));
    }

    TEST_CASE("inspector_panel - a section's menu copies its component as JSON") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Copied");
        select(editor, guid);
        move_to(editor, guid, 3.0f, 0.0f, 0.0f);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        capture_clipboard();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // Collapsed too: the menu reads the component for the copy.
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        REQUIRE(row_in(TRANSFORM, "/position") == nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(TRANSFORM)));
        click_menu_item(editor, panel, scope, inspector_panel::COPY_JSON_ITEM);
        const core::result<core::json::document> copied = core::json::document::parse(gClipboard);
        REQUIRE(copied.has_value());
        CHECK(copied.value().root()["position"][0].as_f32() == doctest::Approx(3.0f));
    }

    TEST_CASE("inspector_panel - a pinned value and what a wider pin keeps show the persisted mark") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(field_line(TRANSFORM, "/position") != kit::colour_token::PERSIST);
        CHECK(field_line(TRANSFORM, "/scale") != kit::colour_token::PERSIST);

        // editor UX round 2, item 14d: the field pinned by an Alt + left click.
        alt_click_row(editor, panel, scope, TRANSFORM, "/position");
        CHECK(field_line(TRANSFORM, "/position") == kit::colour_token::PERSIST);
        CHECK(field_line(TRANSFORM, "/scale") != kit::colour_token::PERSIST);
        // The pinned row's pin shows it is pinned; the header's that pins inside keep part of the component.
        CHECK(text_of(*record().find_id(row_pin(TRANSFORM, "/position"))).starts_with("Pinned"));
        CHECK(text_of(*record().find_id(header_pin(TRANSFORM))).starts_with("Pins inside"));

        activate(editor, panel, scope, header_pin(TRANSFORM));
        CHECK(field_line(TRANSFORM, "/position") == kit::colour_token::PERSIST);
        CHECK(field_line(TRANSFORM, "/scale") == kit::colour_token::PERSIST);
        CHECK(text_of(*record().find_id(row_pin(TRANSFORM, "/scale"))).starts_with("Kept when play stops"));
        activate(editor, panel, scope, header_pin(TRANSFORM));
        CHECK(field_line(TRANSFORM, "/position") != kit::colour_token::PERSIST);

        activate(editor, panel, scope, entity_pin());
        CHECK(field_line(TRANSFORM, "/position") == kit::colour_token::PERSIST);
        CHECK(field_line(TRANSFORM, "/scale") == kit::colour_token::PERSIST);
        activate(editor, panel, scope, entity_pin());
        CHECK(field_line(TRANSFORM, "/scale") != kit::colour_token::PERSIST);
        (void) editor.ok("play.stop");
    }

    /*-----------------------------------------------------------------------*/
    // Changed in play

    TEST_CASE("inspector_panel - the changed-in-play dot appears after a change during play, never while editing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto header_dot = [&]() {
            const kit::record_item *header = section_of(TRANSFORM);
            REQUIRE(header != nullptr);
            return inside(kit::widget_kind::DOT, header->bounds) != nullptr;
        };
        const auto row_dot = [&](std::string_view row) {
            const kit::record_item *found = row_in(TRANSFORM, row);
            REQUIRE(found != nullptr);
            return inside(kit::widget_kind::DOT, found->bounds) != nullptr;
        };
        move_to(editor, guid, 1.0f, 0.0f, 0.0f);
        draw(editor, panel, scope);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK(record().count(kit::widget_kind::DOT) == 0);

        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        CHECK(panel.components_drawn() > 0);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK(record().count(kit::widget_kind::DOT) == 0);

        const u64 revision = editor.context().revision();
        move_to(editor, guid, 4.0f, 0.0f, 0.0f);
        CHECK(editor.context().revision() != revision);
        draw(editor, panel, scope);
        CHECK(panel.changed_in_play(TRANSFORM));
        // The open section's rows say what changed; its header repeats it only while they are hidden (3.16.12).
        CHECK_FALSE(header_dot());
        // Only what changed: the position's row, not the scale's, nor the name.
        CHECK(row_dot("/position"));
        CHECK_FALSE(row_dot("/scale"));
        CHECK_FALSE(panel.changed_in_play(NAME));
        const kit::record_item *dot = inside(kit::widget_kind::DOT, row_in(TRANSFORM, "/position")->bounds);
        REQUIRE(dot != nullptr);
        CHECK(dot->fill == kit::colour_token::PLAY);
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        draw(editor, panel, scope);
        CHECK(header_dot());
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        draw(editor, panel, scope);
        CHECK_FALSE(header_dot());

        // Back to the value of before play: no dot.
        move_to(editor, guid, 1.0f, 0.0f, 0.0f);
        draw(editor, panel, scope);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK_FALSE(row_dot("/position"));

        move_to(editor, guid, 5.0f, 0.0f, 0.0f);
        (void) editor.ok("play.stop");
        draw(editor, panel, scope);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        CHECK(record().count(kit::widget_kind::DOT) == 0);
    }

    TEST_CASE("inspector_panel - a component or an entity new in play counts as changed") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        REQUIRE(record().count(kit::widget_kind::DOT) == 0);

        SUBCASE("a component added during play") {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
            draw(editor, panel, scope);
            CHECK(panel.changed_in_play(SPRITE));
            CHECK_FALSE(panel.changed_in_play(TRANSFORM));
            REQUIRE(section_of(SPRITE) != nullptr);
            // Open, every value of the new component is new in play: each row carries the dot, not the header.
            CHECK(inside(kit::widget_kind::DOT, section_of(SPRITE)->bounds) == nullptr);
            REQUIRE(row_in(SPRITE, "/size") != nullptr);
            CHECK(inside(kit::widget_kind::DOT, row_in(SPRITE, "/size")->bounds) != nullptr);
            // Collapsed, it is read for the marker alone, which still finds nothing of it in the snapshot, and the
            // header shows the dot its hidden rows would.
            activate(editor, panel, scope, section_of(SPRITE)->id);
            move_to(editor, guid, 0.0f, 0.0f, 0.0f);
            draw(editor, panel, scope);
            CHECK(panel.marker_reads() > 0);
            CHECK(panel.changed_in_play(SPRITE));
            CHECK(inside(kit::widget_kind::DOT, section_of(SPRITE)->bounds) != nullptr);
        }
        SUBCASE("an entity created during play") {
            const std::string spawned = editor.create_entity("Spawned");
            select(editor, spawned);
            draw(editor, panel, scope);
            CHECK(panel.changed_in_play(TRANSFORM));
            CHECK(panel.changed_in_play(NAME));
            CHECK(record().count(kit::widget_kind::DOT) > 0);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a draw that shows no entity leaves no change marker behind") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        move_to(editor, guid, 4.0f, 0.0f, 0.0f);
        draw(editor, panel, scope);
        REQUIRE(panel.changed_in_play(TRANSFORM));

        SUBCASE("nothing selected, then stopped") {
            (void) editor.ok("selection.clear");
            draw(editor, panel, scope);
            CHECK_FALSE(panel.changed_in_play(TRANSFORM));
            (void) editor.ok("play.stop");
            draw(editor, panel, scope);
            CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        }
        SUBCASE("the selected entity is gone") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
            draw(editor, panel, scope);
            CHECK_FALSE(panel.changed_in_play(TRANSFORM));
            (void) editor.ok("play.stop");
        }
        // Selected again, the entity is marked anew.
        select(editor, guid);
        (void) editor.ok("play.start");
        move_to(editor, guid, 6.0f, 0.0f, 0.0f);
        draw(editor, panel, scope);
        CHECK(panel.changed_in_play(TRANSFORM));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a collapsed component shows its dot without drawing its fields, read once per key") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        const u32 openFields = panel.fields_marked();
        // The entity's own sections (its name, its guid) are collapsed until opened: read for their markers alone.
        const u32 collapsedByDefault = panel.marker_reads();
        CHECK(collapsedByDefault > 0);
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        CHECK(panel.fields_marked() < openFields);
        CHECK_FALSE(panel.changed_in_play(TRANSFORM));
        // The marker of the open section still holds: nothing moved the key, so collapsing reads nothing.
        CHECK(panel.marker_reads() == collapsedByDefault);

        move_to(editor, guid, 2.0f, 0.0f, 0.0f);
        draw(editor, panel, scope);
        CHECK(panel.changed_in_play(TRANSFORM));
        CHECK(inside(kit::widget_kind::DOT, section_of(TRANSFORM)->bounds) != nullptr);
        CHECK(panel.fields_marked() < openFields);
        // The command moved the key: each collapsed section is read once for it.
        const u32 reads = panel.marker_reads();
        CHECK(reads == collapsedByDefault * 2 + 1);
        // Nothing moved the key (no command, no pin, no simulated frame): no read.
        draw(editor, panel, scope);
        CHECK(panel.marker_reads() == reads);
        // Paused frames do not simulate: still none.
        (void) editor.ok("play.pause");
        draw(editor, panel, scope);
        const u32 paused = panel.marker_reads();
        editor.pump(2);
        draw(editor, panel, scope);
        CHECK(panel.marker_reads() == paused);
        // A simulated frame may have changed any value: read again.
        (void) editor.ok("play.resume");
        editor.pump(1);
        draw(editor, panel, scope);
        CHECK(panel.marker_reads() == paused + collapsedByDefault + 1);
        CHECK(panel.changed_in_play(TRANSFORM));
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - a Mover changing slots marks Speed against its own starting value") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {
          declared_class("Game.Runner", {{"speed", scripting::script_field_kind::INT32, "0"}}),
          declared_class("Game.Mover", {{"speed", scripting::script_field_kind::INT32, "0"}}),
        });
        const auto guid = editor.create_entity("Drone");
        for (const int speed : {1, 9}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", speed == 1 ? "Game.Runner" : "Game.Mover"},
              {"fields", core::json::object({{"speed", speed}})},
            }));
        }
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = editor.scene().find_guid(uuid_of(guid));
        runtime.remove_script(entity, runtime.scripts_of(entity).front());
        const auto marked = [&]() {
            draw(editor, panel, scope);
            const auto *row = row_in(SCRIPT_SECTION, "/scripts/0/fields/speed");
            REQUIRE(row != nullptr);
            return inside(kit::widget_kind::DOT, row->bounds) != nullptr;
        };
        CHECK_FALSE(marked());
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 1},
        }));
        CHECK(marked());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a running script shows no dot until play changes one of its fields") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Tuned", {"speed", "count"});
        const std::string guid = editor.create_entity("Scripted");
        // count is set while editing, speed keeps its class default: the snapshot's script holds count only.
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.Tuned"},
            {"fields", core::json::object({{"count", 2}})},
          })
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        const core::json::document live =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        // Running: started, and every field of the class.
        REQUIRE(live.root()["value"]["scripts"][0]["started"].as_bool());
        REQUIRE(live.root()["value"]["scripts"][0]["fields"].contains("speed"));
        draw(editor, panel, scope);
        CHECK_FALSE(panel.changed_in_play(SCRIPT));
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(inside(kit::widget_kind::DOT, section_of(SCRIPT_SECTION)->bounds) == nullptr);
        std::string_view changedRow = {};

        SUBCASE("a field left at its class default") {
            (void) editor.ok(
              "component.set",
              core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 7}})
            );
            changedRow = "/scripts/0/fields/speed";
        }
        SUBCASE("a field set while editing") {
            (void) editor.ok(
              "component.set",
              core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.count"}, {"value", 3}})
            );
            changedRow = "/scripts/0/fields/count";
        }
        draw(editor, panel, scope);
        CHECK(panel.changed_in_play(SCRIPT));
        // Open, the section's header leaves the dot to its rows (3.16.12).
        CHECK(inside(kit::widget_kind::DOT, section_of(SCRIPT_SECTION)->bounds) == nullptr);
        // The field's own row shows it; its neighbour does not.
        const kit::record_item *row = row_in(SCRIPT_SECTION, changedRow);
        REQUIRE(row != nullptr);
        CHECK(inside(kit::widget_kind::DOT, row->bounds) != nullptr);
        const std::string_view other =
          changedRow == "/scripts/0/fields/speed" ? "/scripts/0/fields/count" : "/scripts/0/fields/speed";
        REQUIRE(row_in(SCRIPT_SECTION, other) != nullptr);
        CHECK(inside(kit::widget_kind::DOT, row_in(SCRIPT_SECTION, other)->bounds) == nullptr);
        (void) editor.ok("play.stop");
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - a script's section shows its fields alone, each with its pin, and pins its values") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Tuned", {"speed"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Tuned"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // The entry's class, hash and started flag are not values: no row, so no pin; its fields are.
        const core::json::document live =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        for (const std::string_view member : {"class", "hash", "started"}) {
            CAPTURE(member);
            REQUIRE(live.root()["value"]["scripts"][0].contains(member));
            CHECK(row_in(SCRIPT_SECTION, std::string("/scripts/0/") + std::string(member)) == nullptr);
        }
        const std::string speed = std::string(SCRIPT) + ".scripts[0].fields.speed";
        // editor UX round 2, item 14: no status pin until pinned; an Alt + left click on the row pins it.
        REQUIRE(row_in(SCRIPT_SECTION, "/scripts/0/fields/speed") != nullptr);
        CHECK(row_pin(SCRIPT_SECTION, "/scripts/0/fields/speed") == 0);
        alt_click_row(editor, panel, scope, SCRIPT_SECTION, "/scripts/0/fields/speed");
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].path == speed);
        CHECK(pins(editor)[0].pointer == "/scripts/0/fields/speed");
        // The section's pin keeps all of the script's values, which covers the field's.
        activate(editor, panel, scope, header_pin(SCRIPT_SECTION));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].path == std::string(SCRIPT) + ".scripts[0].fields");
        CHECK(pins(editor)[0].pointer == "/scripts/0/fields");
        CHECK(text_of(*record().find_id(row_pin(SCRIPT_SECTION, "/scripts/0/fields/speed"))).starts_with("Kept"));
        activate(editor, panel, scope, header_pin(SCRIPT_SECTION));
        CHECK(pins(editor).empty());
        (void) editor.ok("play.stop");
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #421 a stopped script lists every field of its class, at the code's default") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Swing", {
          {"Width", kind::FLOAT, "2.5"},
          {"TurnDegreesPerSecond", kind::FLOAT, "90"},
          {"Title", kind::STRING, "\"Swing\""},
        })});
        const std::string guid = editor.create_entity("Swinging");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        (void) editor.ok("scene.save");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const u64 revision = editor.context().revision();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // In the order of the code (#432).
        const std::vector<std::string> listed = {"Width", "TurnDegreesPerSecond", "Title"};
        CHECK(script_row_names(SCRIPT_SECTION) == listed);
        CHECK_FALSE(label_shown("No fields."));
        CHECK_FALSE(label_shown("Not compiled yet"));
        CHECK(text_of(number_in(SCRIPT_SECTION, "/scripts/0/fields/TurnDegreesPerSecond", 0)) == "90");
        CHECK(text_of(number_in(SCRIPT_SECTION, "/scripts/0/fields/Width", 0)) == "2.5");
        // Listing them is not an edit: the entity still holds none of them.
        CHECK(own_fields(editor, guid).root().size() == 0);
        CHECK(editor.context().revision() == revision);
        CHECK_FALSE(editor.context().scene_dirty());

        // An edit makes that one value the entity's own, undo takes it back.
        const u32 width = number_in(SCRIPT_SECTION, "/scripts/0/fields/Width", 0).id;
        type_into(editor, panel, scope, width, "4");
        REQUIRE(own_fields(editor, guid).root().size() == 1);
        CHECK(own_fields(editor, guid).root()["Width"].as_f64() == 4.0);
        // Back at the default by hand, it stays the entity's own.
        type_into(editor, panel, scope, width, "2.5");
        REQUIRE(own_fields(editor, guid).root().size() == 1);
        CHECK(own_fields(editor, guid).root()["Width"].as_f64() == 2.5);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(own_fields(editor, guid).root().size() == 0);

        // Playing lists the same rows in the same order.
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == listed);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a script menu closes when its slot changes class on either row") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {
          declared_class("Game.A", {}), declared_class("Game.C", {}), declared_class("Game.B", {}),
        });
        const auto first = editor.create_entity("First");
        const auto last = editor.create_entity("Last");
        for (const auto &target : {first, last}) {
            for (const auto *name : {"Game.A", "Game.C", "Game.B"}) {
                (void) editor.ok("script.attach", core::json::object({{"entity", target}, {"className", name}}));
            }
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, last})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND = "conjure.scripting.script_component[1]";
        auto section = SCRIPT_SECTION;
        SUBCASE("another class in the first slot") {}
        SUBCASE("another class in the second slot") {
            section = SECOND;
        }
        REQUIRE(section_of(section) != nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(section)));
        REQUIRE(record().find(inspector_panel::REMOVE_ITEM) != nullptr);
        const auto got = editor.ok("component.get", core::json::object({{"entity", last}, {"path", "script"}}));
        const auto entries = got.root()["value"]["scripts"];
        REQUIRE(entries.size() == 3);
        auto moved = core::json::document::array();
        moved.push_back(entries[2]);
        moved.push_back(entries[0]);
        moved.push_back(entries[1]);
        (void) editor.ok("component.set", core::json::object({
          {"entity", last}, {"path", "script.scripts"}, {"value", moved},
        }));
        draw(editor, panel, scope);
        CHECK(record().find(inspector_panel::REMOVE_ITEM) == nullptr);
    }

    TEST_CASE("inspector_panel - a script menu follows edits only while the class stays in place") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {
          declared_class("Game.A", {{"Speed", scripting::script_field_kind::INT32, "0"}}),
          declared_class("Game.C", {{"Speed", scripting::script_field_kind::INT32, "0"}}),
          declared_class("Game.B", {}),
          declared_class("Game.D", {}),
        });
        const auto guid = editor.create_entity("Twins");
        for (const int speed : {1, 2}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", speed == 1 ? "Game.A" : "Game.C"},
              {"fields", core::json::object({{"Speed", speed}})},
            }));
        }
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.B"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        REQUIRE(record().find(inspector_panel::REMOVE_ITEM) != nullptr);

        const auto scripts = [&] {
            return editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        };
        const auto before = scripts();
        const auto entries = before.root()["value"]["scripts"];
        REQUIRE(entries.size() == 3);
        auto replacement = core::json::document::array();
        bool sameCount = false;
        SUBCASE("remove the first script") {
            replacement.push_back(entries[1]);
        }
        SUBCASE("replace the first script and keep the total length") {
            replacement.push_back(entries[1]);
            replacement.push_back(core::json::object({{"class", "Game.D"}}));
        }
        SUBCASE("edit the first script and add a D") {
            auto changed = core::json::document::from_value(entries[0]);
            changed.set("fields", core::json::object({{"Speed", 3}}));
            sameCount = true;
            replacement.push_back(changed);
            replacement.push_back(entries[1]);
            replacement.push_back(entries[2]);
        }
        if (sameCount) {
            replacement.push_back(core::json::object({{"class", "Game.D"}}));
        } else {
            replacement.push_back(entries[2]);
        }
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "script.scripts"}, {"value", replacement},
        }));
        draw(editor, panel, scope);
        CHECK((record().find(inspector_panel::REMOVE_ITEM) != nullptr) == sameCount);
        const auto after = scripts();
        CHECK(after.root()["value"]["scripts"].size() == replacement.root().size());
        CHECK(after.root()["value"]["scripts"][0]["fields"]["Speed"].as_i64() == (sameCount ? 3 : 2));
    }

    TEST_CASE("inspector_panel - mixed Reset releases even an explicit default on the primary") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Run", {
          {"Speed", kind::INT32, "5"}, {"Count", kind::INT32, "2"},
        })});
        const auto first = editor.create_entity("First");
        const auto last = editor.create_entity("Last");
        for (const auto &target : {first, last}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", target}, {"className", "Game.Run"},
              {"fields", core::json::object({{"Speed", target == first ? 9 : 5}, {"Count", 2}})},
            }));
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, last})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        bool play = false;
        bool paste = false;
        SUBCASE("Reset in Edit") {}
        SUBCASE("Reset in Play") {
            play = true;
            (void) editor.ok("play.start");
            editor.pump(2);
        }
        SUBCASE("pasting the same number is not Reset") {
            paste = true;
        }
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        gClipboard = "5";
        const auto depth = editor.context().undo().cursor();
        constexpr std::string_view SPEED = "/scripts/0/fields/Speed";
        open_field_menu(editor, panel, scope, SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, SPEED);
        const auto action = paste ? PASTE_VALUE_ITEM : RESET_VALUE_ITEM;
        REQUIRE(can_choose(action));
        click_menu_item(editor, panel, scope, action);
        for (const auto &target : {first, last}) {
            const auto fields = own_fields(editor, target);
            CHECK(fields.root()["Count"].as_i64() == 2);
            CHECK(fields.root().contains("Speed") == (play || paste));
            if (play || paste) {
                CHECK(fields.root()["Speed"].as_i64() == 5);
            }
        }
        CHECK(editor.context().undo().cursor() == depth + (play ? 0u : 1u));
        (void) editor.ok(play ? "play.stop" : "history.undo");
        CHECK(own_fields(editor, first).root()["Speed"].as_i64() == 9);
        CHECK(own_fields(editor, last).root()["Speed"].as_i64() == 5);
    }

    TEST_CASE("inspector_panel - #430 a script's field reset holds no value of its own and follows the code again") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Swing", {
          {"Steps", kind::INT32, "3"},
          {"Title", kind::STRING, "\"Swing\""},
          {"Path", kind::LIST, "[1,2]", false, kind::INT32},
        })});
        const std::string guid = editor.create_entity("Swinging");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Swing"},
          {"fields", core::json::object({{"Steps", 8}, {"Title", "Mine"}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        constexpr std::string_view STEPS = "/scripts/0/fields/Steps";
        REQUIRE(row_in(SCRIPT_SECTION, STEPS) != nullptr);
        CHECK(row_in(SCRIPT_SECTION, STEPS)->text == kit::colour_token::BODY_TEXT);
        open_field_menu(editor, panel, scope, SCRIPT_SECTION, row, STEPS);
        REQUIRE(can_choose(RESET_VALUE_ITEM));
        click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
        CHECK_FALSE(own_fields(editor, guid).root().contains("Steps"));
        CHECK(own_fields(editor, guid).root()["Title"].as_string() == "Mine");
        CHECK(row_in(SCRIPT_SECTION, STEPS)->text == kit::colour_token::MUTED);
        open_field_menu(editor, panel, scope, SCRIPT_SECTION, row, STEPS);
        CHECK_FALSE(can_choose(RESET_VALUE_ITEM));
        close_menu(editor, panel, scope);
        // What a script would not read as the field's value does not fit.
        for (const std::string_view text : {"\"8\"", "2.5", "3000000000", "[1]"}) {
            CAPTURE(text);
            gClipboard = text;
            open_field_menu(editor, panel, scope, SCRIPT_SECTION, row, STEPS);
            CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
            close_menu(editor, panel, scope);
        }
        gClipboard = "12";
        shift_click(editor, panel, scope, label_at(SCRIPT_SECTION, row, STEPS), ImGuiMouseButton_Left);
        CHECK(own_fields(editor, guid).root()["Steps"].as_i64() == 12);
        (void) editor.ok("history.undo");
        CHECK_FALSE(own_fields(editor, guid).root().contains("Steps"));
        (void) editor.ok("history.undo");
        CHECK(own_fields(editor, guid).root()["Steps"].as_i64() == 8);
        // A list as a whole.
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        gClipboard = "[5,6,7]";
        const kit::widget_kind group = kit::widget_kind::PROPERTY_GROUP;
        const math::vec2 path = label_at(SCRIPT_SECTION, group, "/scripts/0/fields/Path");
        shift_click(editor, panel, scope, path, ImGuiMouseButton_Left);
        CHECK(own_fields(editor, guid).root()["Path"].size() == 3);
        // While the game runs the script holds every field, so the code's value is written.
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        open_field_menu(editor, panel, scope, SCRIPT_SECTION, row, STEPS);
        REQUIRE(can_choose(RESET_VALUE_ITEM));
        click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
        REQUIRE(own_fields(editor, guid).root().contains("Steps"));
        CHECK(own_fields(editor, guid).root()["Steps"].as_i64() == 3);
        CHECK_FALSE(label_shown("Not running."));
        (void) editor.ok("play.stop");
        CHECK(own_fields(editor, guid).root()["Steps"].as_i64() == 8);
    }

    TEST_CASE("inspector_panel - #432 a script's rows are in the order of its code, values the class lost after them") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const auto load = [&editor](std::initializer_list<declared_field> fields) {
            load_script_classes(editor, {declared_class("Game.Ordered", fields)});
        };
        load({{"Zoom", kind::INT32}, {"Old", kind::INT32}, {"Gone", kind::INT32}, {"Angle", kind::INT32}});
        const std::string guid = editor.create_entity("Ordered");
        // The entity holds values in an order of their own.
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Ordered"},
          {"fields", core::json::object({{"Old", 1}, {"Gone", 2}, {"Angle", 3}, {"Zoom", 4}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        using names = std::vector<std::string>;
        CHECK(script_row_names(SCRIPT_SECTION) == names{"Zoom", "Old", "Gone", "Angle"});
        const auto held_names = [&] {
            const core::json::document own = own_fields(editor, guid);
            names held = {};
            for (const core::json::member member : own.root().members()) {
                held.emplace_back(member.key);
            }
            return held;
        };
        const names before = held_names();
        REQUIRE(before.size() == 4);
        // Two fields leave the class and one is hidden; the code is rearranged as well.
        load({
          {"Middle", kind::INT32}, {"Zoom", kind::INT32}, {"Secret", kind::INT32, "0", true}, {"Angle", kind::INT32},
        });
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == names{"Middle", "Zoom", "Angle", "Gone", "Old"});
        // What the entity holds keeps its own order, so the scene file does not change.
        CHECK(held_names() == before);
        const u32 angle = number_in(SCRIPT_SECTION, "/scripts/0/fields/Angle", 0).id;
        type_into(editor, panel, scope, angle, "7");
        CHECK(held_names() == before);
        CHECK(own_fields(editor, guid).root()["Angle"].as_i64() == 7);
    }

    TEST_CASE("regression - #421 a script's unset fields follow the code after a compile, its own values stay") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Mover", {
          {"Speed", kind::INT32, "5"},
          {"Steps", kind::INT32, "3"},
        })});
        const std::string guid = editor.create_entity("Moving");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Mover"},
          {"fields", core::json::object({{"Speed", 8}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto shown = [](std::string_view name) {
            return std::string(text_of(number_in(SCRIPT_SECTION, std::format("/scripts/0/fields/{}", name), 0)));
        };
        CHECK(shown("Speed") == "8");
        CHECK(shown("Steps") == "3");
        // Both defaults change in the code, and it gets a third field.
        load_script_classes(editor, {declared_class("Game.Mover", {
          {"Speed", kind::INT32, "6"},
          {"Steps", kind::INT32, "4"},
          {"Added", kind::INT32, "1"},
        })});
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"Speed", "Steps", "Added"});
        CHECK(shown("Speed") == "8");
        CHECK(shown("Steps") == "4");
        CHECK(shown("Added") == "1");
        // Speed becomes a text in the code: the number the entity holds does not fit it, so the game reads the default.
        load_script_classes(editor, {declared_class("Game.Mover", {{"Speed", kind::STRING, "\"fast\""}})});
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *speed = row_in(SCRIPT_SECTION, "/scripts/0/fields/Speed");
        REQUIRE(speed != nullptr);
        const kit::record_item *text = inside(kit::widget_kind::TEXT_FIELD, speed->bounds);
        REQUIRE(text != nullptr);
        CHECK(text_of(*text) == "fast");
        CHECK(own_fields(editor, guid).root()["Speed"].as_i64() == 8);
    }

    TEST_CASE("regression - #421 a script whose class is not loaded lists its own values and says why") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Gone"},
          {"fields", core::json::object({{"speed", 2}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed"});
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
        CHECK(label_shown("Game.Gone"));
        CHECK_FALSE(label_shown("No fields."));
        // Compiled: its fields are there and the note is gone.
        load_script_classes(editor, {declared_class("Game.Gone", {
          {"speed", kind::INT32, "1"},
          {"count", kind::INT32, "7"},
        })});
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed", "count"});
        CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Gone");
        CHECK_FALSE(label_shown("Not compiled yet"));
        // Shutdown also drops the class. No file ever declared it.
        editor.context().scripting()->shutdown();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
        CHECK_FALSE(label_shown("Not compiled yet"));
    }

    TEST_CASE("inspector_panel - #430 a Missing Script allows copying its values but refuses edits") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Lost");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Gone"},
          {"fields", core::json::object({{"Speed", 7}, {"Path", core::json::array({1, 2, 3, 4, 5})}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        REQUIRE(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
        const auto before = own_fields(editor, guid);
        const auto count = editor.context().undo().size();
        capture_clipboard();
        const auto check = [&](kit::widget_kind kind, std::string_view name, std::string_view replacement) {
            const std::string key = std::format("/scripts/0/fields/{}", name);
            const math::vec2 place = label_at(SCRIPT_SECTION, kind, key);
            gClipboard.clear();
            shift_click(editor, panel, scope, place, ImGuiMouseButton_Right);
            CHECK(clipboard_json().root() == before.root()[name]);
            gClipboard = replacement;
            shift_click(editor, panel, scope, place, ImGuiMouseButton_Left);
            open_field_menu(editor, panel, scope, SCRIPT_SECTION, kind, key);
            CHECK(can_choose(COPY_VALUE_ITEM));
            CHECK_FALSE(can_choose(RESET_VALUE_ITEM));
            CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
            close_menu(editor, panel, scope);
            CHECK(own_fields(editor, guid) == before);
            CHECK(editor.context().undo().size() == count);
        };
        check(kit::widget_kind::PROPERTY_ROW, "Speed", "8");
        check(kit::widget_kind::PROPERTY_GROUP, "Path", "[2,3,4,5,6]");
        CHECK(gClipboardReads == 0);
    }

    TEST_CASE("regression - #424 an editor without .NET says that scripting is unavailable, not to compile") {
        engine::engine_config config = {};
        editor_test::headless_editor_options options = {};
        SUBCASE("the class has no file either") {}
        SUBCASE("the script is in assets") {
            options.beforeStart = [](const std::filesystem::path &project) {
                editor_test::write_file_with_folders(
                  project / "assets" / "Mover.cs",
                  "namespace Game; public class Mover : Conjure.ScriptBehaviour {}"
                );
            };
        }
        editor_test::headless_editor editor(options);
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Mover"},
          {"fields", core::json::object({{"speed", 2}})},
        }));
        select(editor, guid);
        // The null host nobody asked for is what an editor has that found no .NET. It is READY all the same.
        engine::engine_context &services = editor.context().engine().context();
        REQUIRE(services.config != nullptr);
        config = *services.config;
        config.scripting.useNullHost = false;
        services.config = &config;
        REQUIRE(editor.context().scripting()->status() == scripting::script_host_status::READY);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK_FALSE(label_shown("Not compiled yet"));
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed"});
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        if (options.beforeStart) {
            CHECK(label_shown("Scripts can't run:"));
            CHECK(label_shown("no .NET found"));
            CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Mover");
        } else {
            CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
            CHECK(label_shown("Game.Mover"));
        }
    }

    TEST_CASE("inspector_panel - #488 a failed compile keeps the fields and opens the source below the title") {
        const testing::temp_directory tools;
        editor_test::headless_editor_options options = {};
        options.compileScripts = true;
        options.beforeStart = [](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              root / "assets" / "scripts" / "Swing.cs",
              "namespace Game; public class Swing : Conjure.ScriptBehaviour {}"
            );
            editor_test::write_script_build(
              root, R"({"classes":[{"name":"Game.Swing","fields":[{"name":"Speed","kind":"INT32","default":2}]}]})"
            );
        };
        editor_test::headless_editor editor(options);
        const auto guid = editor.create_entity("Pendulum");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        select(editor, guid);
        editor_test::use_fake_dotnet(
          editor, tools, "when build echo-exit 1 Swing.cs(3,1): error CS1002: ; expected [Game.csproj]\necho 10.0.100\n"
        );
        editor.log().allow_errors();
        editor_test::parked_client agent(editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        REQUIRE(agent.wait().errorCode == protocol_error_code::COMPILE_FAILED);
        editor.pump(2);
        std::filesystem::path opened = {};
        editor.context().set_file_opener([&opened](const std::filesystem::path &file, bool reveal) {
            CHECK_FALSE(reveal);
            opened = file;
            return core::result<void>::success();
        });
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *header = section_of(SCRIPT_SECTION);
        REQUIRE(header != nullptr);
        CHECK(text_of(*header) == "Swing");
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"Speed"});
        CHECK_FALSE(label_shown("Swing.cs has an error"));
        const auto *button = record().find("open_failed_script");
        REQUIRE(button != nullptr);
        CHECK(text_of(*button) == "Open Script");
        CHECK(button->bounds.min.y >= header->bounds.max.y);
        const auto at = centre_of(*button);
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        editor.pump(2);
        CHECK(opened.filename() == "Swing.cs");
    }

    TEST_CASE("inspector_panel - #488 only the failing script opens its last source after the declaration is lost") {
        const testing::temp_directory tools;
        editor_test::headless_editor_options options = {};
        options.compileScripts = true;
        options.beforeStart = [](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              root / "assets/scripts/Swing.cs", "namespace Game; public class Swing : Conjure.ScriptBehaviour {}"
            );
            editor_test::write_script_build(root, R"({"classes":[{"name":"Game.Swing","fields":[]}]})");
        };
        editor_test::headless_editor editor(options);
        const auto guid = editor.create_entity("Scripted");
        bool failing = false;
        SUBCASE("a comment hides the loaded class") {
            failing = true;
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        }
        SUBCASE("another file has not compiled because of this one") {
            (void) editor.ok("script.write", editor_test::script_write_args(
              "Door.cs", "namespace Game; public class Door : Conjure.ScriptBehaviour {}"
            ));
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Door"}}));
        }
        select(editor, guid);
        editor_test::use_fake_dotnet(
          editor, tools, "when build echo-exit 1 Swing.cs(3,1): error CS1035: End needed [Game.csproj]\necho 10.0.100\n"
        );
        editor.log().allow_errors();
        (void) editor.ok("script.write", editor_test::script_write_args("Swing.cs", "/* namespace Game; class Swing"));
        editor_test::parked_client agent(editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        REQUIRE(agent.wait().errorCode == protocol_error_code::COMPILE_FAILED);
        editor.pump(2);
        std::filesystem::path opened = {};
        editor.context().set_file_opener([&opened](const std::filesystem::path &file, bool) {
            opened = file;
            return core::result<void>::success();
        });
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *button = record().find("open_failed_script");
        if (!failing) {
            CHECK(button == nullptr);
            CHECK(label_shown("Not compiled:"));
            CHECK(label_shown("Swing.cs has an error"));
            return;
        }
        REQUIRE(button != nullptr);
        const auto point = centre_of(*button);
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(point.x, point.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        editor.pump(2);
        CHECK(opened == editor.project_directory() / "assets/scripts/Swing.cs");
    }

    TEST_CASE("inspector_panel - #424 a script moved out while closed shows its lost class and disabled values") {
        const testing::temp_directory project("lost_script");
        const std::filesystem::path file = project.path() / "assets" / "enemies" / "Swing.cs";
        editor_test::headless_editor_options options = {};
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        options.compileScripts = true;
        options.beforeStart = [&file](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              file,
              "namespace Game; public class Swing : Conjure.ScriptBehaviour {}"
            );
            editor_test::write_script_build(
              root,
              R"({"classes":[{"name":"Game.Swing","fields":[{"name":"Speed","kind":"INT32","default":2},)"
              R"({"name":"Spin","kind":"INT32","default":7},)"
              R"({"name":"Secret","kind":"INT32","default":1,"meta":{"hidden":true}}]}]})"
            );
        };
        std::string guid = {};
        {
            editor_test::headless_editor first(options);
            REQUIRE(first.context().scripting()->classes().find("Game.Swing") != nullptr);
            guid = first.create_entity("Swing");
            (void) first.ok("script.attach", core::json::object({
              {"entity", guid},
              {"className", "Game.Swing"},
              {"fields", core::json::object({{"Speed", 6}, {"Secret", 3}})},
            }));
            (void) first.ok("scene.save");
        }
        bool moved = false;
        SUBCASE("gone") {
            std::error_code error = {};
            std::filesystem::rename(file, project.path() / "Swing.cs", error);
            REQUIRE_FALSE(error);
            moved = true;
        }
        SUBCASE("still there, awaiting a build") {
            editor_test::write_file_with_folders(
              file,
              "namespace Game; public class Swing : Conjure.ScriptBehaviour {"
            );
        }
        options.beforeStart = {};
        options.withScene = false;
        options.extraProjectJson = R"("startup_scene": "scenes/test.scene.json")";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting()->classes().find("Game.Swing") == nullptr);
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(own_fields(editor, guid).root()["Secret"].as_i64() == 3);
        if (!moved) {
            CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Swing");
            CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"Speed", "Spin"});
            CHECK(text_of(number_in(SCRIPT_SECTION, "/scripts/0/fields/Spin", 0)) == "7");
            CHECK(label_shown("Not compiled yet"));
            CHECK(record().find(inspector_panel::LOCATE_SCRIPT_KEY) == nullptr);
            return;
        }
        CHECK(text_of(*section_of(SCRIPT_SECTION)) == "Missing Script");
        CHECK(label_shown("Game.Swing"));
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"Speed"});
        editor.pump(2);
        const std::vector<std::string> warnings = editor.log().messages(core::log_level::WARN);
        CHECK(std::ranges::count_if(warnings, [](const std::string &line) {
            return line.find("Missing Script: Game.Swing on 'Swing'") != std::string::npos;
        }) == 1);
        const kit::record_item &speed = number_in(SCRIPT_SECTION, "/scripts/0/fields/Speed", 0);
        CHECK(text_of(speed) == "6");
        CHECK(speed.has(kit::item_state_flags::DISABLED));
        const kit::record_item &locate = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::LOCATE_SCRIPT_KEY));
        const kit::record_item &remove = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REMOVE_SCRIPT_KEY));
        CHECK(text_of(locate) == "Locate");
        CHECK(text_of(remove) == "Remove");
        CHECK(locate.bounds.max.y < speed.bounds.min.y);
        CHECK_FALSE(remove.has(kit::item_state_flags::DISABLED));
        activate(editor, panel, scope, locate.id);
        CHECK(panel.take_locate_request() == scripting::script_name_hash("Game.Swing"));
        CHECK(panel.take_locate_request() == 0);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        const kit::record_item &open = CONJURE_REQUIRE_NOT_NULL(menu_item(inspector_panel::OPEN_SCRIPT_ITEM));
        CHECK(open.has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("inspector_panel - #424 a folded script opens when lost and both actions fit at each scale") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Swing", {"speed"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(900.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const u32 folded = CONJURE_REQUIRE_NOT_NULL(section_of(SCRIPT_SECTION)).id;
        REQUIRE_FALSE(script_row_names(SCRIPT_SECTION).empty());
        activate(editor, panel, scope, folded);
        REQUIRE(script_row_names(SCRIPT_SECTION).empty());
        load_script_classes(editor, {});
        REQUIRE(uiKit.kit().applied_theme().has_value());
        const theme applied = *uiKit.kit().applied_theme();
        for (const f32 scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(applied, scale);
            CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(applied, scale, folders));
            uiKit.kit().set_metrics(nullptr);
            for (int frame = 0; frame < 3; ++frame) {
                draw(editor, panel, scope, ImVec2(340.0f * scale, PANEL_SIZE.y));
            }
            const kit::record_item &header = CONJURE_REQUIRE_NOT_NULL(section_of(SCRIPT_SECTION));
            CHECK(header.id != folded);
            const auto &locate = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::LOCATE_SCRIPT_KEY));
            const auto &remove = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REMOVE_SCRIPT_KEY));
            CHECK(locate.bounds.min.y == remove.bounds.min.y);
            CHECK(locate.bounds.max.x < remove.bounds.min.x);
            CHECK(locate.bounds.min.x >= header.bounds.min.x);
            CHECK(remove.bounds.max.x <= header.bounds.max.x);
            for (const kit::record_item *action : {&locate, &remove}) {
                const kit::button_props props = {.label = text_of(*action), .height = kit::control_height::SMALL};
                CHECK(kit::measure(props, uiKit.kit().metrics(), uiKit.kit().tokens()).x <= action->bounds.width());
            }
        }
    }

    TEST_CASE("inspector_panel - #424 Remove takes just the middle of three different missing classes") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        for (const i32 speed : {1, 2, 3}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", std::format("Game.Swing{}", speed)},
              {"fields", core::json::object({{"speed", speed}})},
            }));
        }
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND = "conjure.scripting.script_component[1]";
        const auto &remove = CONJURE_REQUIRE_NOT_NULL(
          in_section(SECOND, kit::widget_kind::BUTTON, inspector_panel::REMOVE_SCRIPT_KEY)
        );
        const usize entries = editor.context().undo().size();
        activate(editor, panel, scope, remove.id);
        REQUIRE(editor.context().undo().size() == entries + 1);
        CHECK(own_fields(editor, guid, 0).root()["speed"].as_i64() == 1);
        CHECK(own_fields(editor, guid, 1).root()["speed"].as_i64() == 3);
        CHECK(section_of("conjure.scripting.script_component[2]") == nullptr);
        (void) editor.ok("history.undo");
        CHECK(own_fields(editor, guid, 1).root()["speed"].as_i64() == 2);
        CHECK(own_fields(editor, guid, 2).root()["speed"].as_i64() == 3);
    }

    TEST_CASE("inspector_panel - Remove on a missing script never detaches the next object's copy") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        for (const auto &guid : {first, second}) {
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        }
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REMOVE_SCRIPT_KEY)).id);
        select(editor, second);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(has_component(editor, first, SCRIPT));
        CHECK(has_component(editor, second, SCRIPT));
    }

    TEST_CASE("inspector_panel - #424 removing the last missing script removes its component until Undo") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Swing"}, {"fields", core::json::object({{"speed", 7}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &remove = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::REMOVE_SCRIPT_KEY));
        activate(editor, panel, scope, remove.id);
        CHECK_FALSE(has_component(editor, guid, SCRIPT));
        (void) editor.ok("history.undo");
        REQUIRE(has_component(editor, guid, SCRIPT));
        CHECK(own_fields(editor, guid).root()["speed"].as_i64() == 7);
    }

    TEST_CASE("inspector_panel - #424 Locate and Remove are disabled in Play and pause") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        SUBCASE("playing") {}
        SUBCASE("paused") {
            (void) editor.ok("play.pause");
        }
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const std::string_view key : {inspector_panel::LOCATE_SCRIPT_KEY, inspector_panel::REMOVE_SCRIPT_KEY}) {
            const auto &action = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            CHECK(action.has(kit::item_state_flags::DISABLED));
            activate(editor, panel, scope, action.id);
        }
        CHECK(panel.take_locate_request() == 0);
        REQUIRE(has_component(editor, guid, SCRIPT));
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        const auto &remove = CONJURE_REQUIRE_NOT_NULL(menu_item(inspector_panel::REMOVE_ITEM));
        CHECK(remove.has(kit::item_state_flags::DISABLED));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - No fields. is what a script without a field to list says") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {
          declared_class("Game.Empty", {}),
          declared_class("Game.Secret", {{"inner", scripting::script_field_kind::INT32, "1", true}}),
        });
        const std::string guid = editor.create_entity("Scripted");
        std::string_view name = {};
        SUBCASE("a class without fields") {
            name = "Game.Empty";
        }
        SUBCASE("a class that hides its only one") {
            name = "Game.Secret";
        }
        (void) editor.ok(
          "script.attach",
          core::json::object({{"entity", guid}, {"className", std::string(name)}})
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION).empty());
        CHECK(label_shown("No fields."));
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION).empty());
        CHECK(label_shown("No fields."));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - adjacent script fields fold in order and a repeated category folds separately") {
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Squad", {{"Speed"}, {"Gap"}, {"Repeat"}, {"Delay"}});
        for (auto &field : type.fields) {
            field.meta = core::json::object({{"category", field.name == "Repeat" ? "" : "Movement"}});
        }
        load_script_classes(editor, {type});
        const auto guid = editor.create_entity("Scout");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Squad"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        using names = std::vector<std::string>;
        CHECK(script_row_names(SCRIPT_SECTION) == names{"Speed", "Gap", "Repeat", "Delay"});
        const auto group = kit::widget_kind::PROPERTY_GROUP;
        const auto &first = CONJURE_REQUIRE_NOT_NULL(in_section(SCRIPT_SECTION, group, "#category/Speed"));
        CHECK(text_of(first) == "Movement");
        CHECK(in_section(SCRIPT_SECTION, group, "#category/Gap") == nullptr);
        CHECK(in_section(SCRIPT_SECTION, group, "#category/Repeat") == nullptr);
        activate(editor, panel, scope, first.id);
        CHECK(script_row_names(SCRIPT_SECTION) == names{"Repeat", "Delay"});
        const auto &last = CONJURE_REQUIRE_NOT_NULL(in_section(SCRIPT_SECTION, group, "#category/Delay"));
        activate(editor, panel, scope, last.id);
        CHECK(script_row_names(SCRIPT_SECTION) == names{"Repeat"});
    }

    TEST_CASE("inspector_panel - a closed category shows the change made to a child during Play") {
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Squad", {{"Speed"}, {"Gap"}});
        for (auto &field : type.fields) {
            field.meta = core::json::object({{"category", "Movement"}});
        }
        load_script_classes(editor, {type});
        const auto guid = editor.create_entity("Scout");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Squad"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto heading = []() -> const kit::record_item & {
            const auto group = kit::widget_kind::PROPERTY_GROUP;
            return CONJURE_REQUIRE_NOT_NULL(in_section(SCRIPT_SECTION, group, "#category/Speed"));
        };
        activate(editor, panel, scope, heading().id);
        CHECK(inside(kit::widget_kind::DOT, heading().bounds) == nullptr);
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "script.scripts[0].fields.Gap"}, {"value", 7},
        }));
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION).empty());
        CHECK(inside(kit::widget_kind::DOT, heading().bounds) != nullptr);
        activate(editor, panel, scope, heading().id);
        CHECK(inside(kit::widget_kind::DOT, heading().bounds) == nullptr);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, "/scripts/0/fields/Gap"));
        CHECK(inside(kit::widget_kind::DOT, row.bounds) != nullptr);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - #421 a [HideInInspector] field of a script is listed neither stopped nor playing") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Mover", {
          {"secret", kind::INT32, "1", true},
          {"speed", kind::INT32, "5"},
        })});
        const std::string guid = editor.create_entity("Moving");
        // Held by the entity, it is hidden all the same.
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Mover"},
          {"fields", core::json::object({{"secret", 2}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed"});
        // An edit of another field leaves it as it is.
        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, "/scripts/0/fields/speed", 0).id, "6");
        CHECK(own_fields(editor, guid).root()["secret"].as_i64() == 2);
        CHECK(own_fields(editor, guid).root()["speed"].as_i64() == 6);
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        REQUIRE(own_fields(editor, guid).root().contains("secret"));
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed"});
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - #308 numeric script ranges constrain edits on every selected object") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Tuning", {
          {"steps", kind::INT32, "77"},
          {"length", kind::INT64, "4"},
          {"weight", kind::FLOAT, "0.5"},
          {"speed", kind::DOUBLE, "0.1"},
          {"secret", kind::INT32, "1", true},
        });
        type.fields[0].meta = core::json::object({{"min", -2.75}, {"max", 3.9}});
        type.fields[1].meta = core::json::object({{"min", 0}, {"max", 6000000000.0}});
        type.fields[2].meta = core::json::object({{"min", -0.6}, {"max", 0.6}});
        type.fields[3].meta = core::json::object({{"min", -0.123456789012}, {"max", 1}});
        load_script_classes(editor, {type});
        const std::string first = editor.create_entity("First");
        const std::string last = editor.create_entity("Last");
        for (const auto &guid : {first, last}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid},
              {"className", "Game.Tuning"},
              {"fields", core::json::object({{"steps", 45}, {"secret", 42}})},
            }));
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, last})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize before = editor.context().undo().size();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view STEPS = "/scripts/0/fields/steps";
        // What both hold: an edit leaves the two alike.
        const auto held = [&] {
            const auto own = own_fields(editor, last);
            CHECK(own_fields(editor, first) == own);
            return own;
        };
        CHECK(editor.context().undo().size() == before);
        CHECK(held().root()["steps"].as_i64() == 45);
        CHECK(text_of(number_in(SCRIPT_SECTION, STEPS, 0)) == "45");
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/secret") == nullptr);
        // Both the old value and the typed one exceed the same limit. Enter must still write that limit.
        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, STEPS, 0).id, "46");
        CHECK(held().root()["steps"].as_i64() == 3);
        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, STEPS, 0).id, "-10");
        CHECK(held().root()["steps"].as_i64() == -2);
        // The value itself scrubs as before, held at the limit. The middle of the field is the track's.
        const auto &scrubbed = number_in(SCRIPT_SECTION, STEPS, 0);
        drag_number(editor, panel, scope, scrubbed, 10.0f - scrubbed.bounds.width() * 0.5f);
        CHECK(held().root()["steps"].as_i64() == 3);
        const auto typeField = [&](std::string_view name, const char *text) {
            const std::string row = std::format("/scripts/0/fields/{}", name);
            type_into(editor, panel, scope, number_in(SCRIPT_SECTION, row, 0).id, text);
        };
        typeField("length", "7000000000");
        typeField("weight", "-2");
        const f32 minimum = held().root()["weight"].as_f32();
        CHECK(minimum == -0.6f);
        CHECK(minimum < -0.59f);
        typeField("weight", "2");
        typeField("speed", "-3");
        const auto typed = held();
        CHECK(typed.root()["length"].as_i64() == 6000000000);
        CHECK(typed.root()["weight"].as_f32() == 0.6f);
        CHECK(typed.root()["weight"].as_f32() > 0.59f);
        CHECK(typed.root()["speed"].as_f64() == -0.123456789012);

        capture_clipboard();
        open_field_menu(editor, panel, scope, SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, STEPS);
        REQUIRE(can_choose(RESET_VALUE_ITEM));
        click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
        CHECK_FALSE(held().root().contains("steps"));
        CHECK(text_of(number_in(SCRIPT_SECTION, STEPS, 0)) == "77");
        CHECK(held().root()["secret"].as_i64() == 42);
        type.fields[0].meta = core::json::object({{"min", 11}, {"max", 12}});
        load_script_classes(editor, {type});
        draw(editor, panel, scope);
        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, STEPS, 0).id, "0");
        CHECK(held().root()["steps"].as_i64() == 11);
        CHECK(held().root()["secret"].as_i64() == 42);
    }

    TEST_CASE("inspector_panel - #308 float endpoints and small script ranges keep their precision") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Traction", {
          {"grip", kind::FLOAT, "0.1"},
          {"friction", kind::FLOAT, "0.01"},
          {"damping", kind::DOUBLE, "0.125"},
          {"speed", kind::DOUBLE, "1.0"},
        });
        type.fields[0].meta = core::json::object({{"min", 0}, {"max", 0.3}});
        type.fields[1].meta = core::json::object({{"min", 0}, {"max", 0.02}});
        type.fields[2].meta = core::json::object({{"min", 0.12}, {"max", 0.13}});
        type.fields[3].meta = core::json::object({{"min", 0}, {"max", 100}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Tyre");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Traction"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);

        SUBCASE("the upper limit is the same float as the script literal") {
            const auto id = number_in(SCRIPT_SECTION, "/scripts/0/fields/grip", 0).id;
            type_into(editor, panel, scope, id, "0.3");
            CHECK(own_fields(editor, guid).root()["grip"].as_f32() == 0.3f);
        }
        SUBCASE("a drag can still stop between the limits") {
            drag_number(editor, panel, scope, number_in(SCRIPT_SECTION, "/scripts/0/fields/friction", 0));
            const f32 moved = own_fields(editor, guid).root()["friction"].as_f32();
            CHECK(moved > 0.01f);
            CHECK(moved < 0.02f);
        }
        SUBCASE("confirming the exact text does not round it to a drag step") {
            constexpr std::string_view DAMPING = "/scripts/0/fields/damping";
            const u32 id = number_in(SCRIPT_SECTION, DAMPING, 0).id;
            type_into(editor, panel, scope, id, "0.123456789012");
            const auto before = editor.context().undo().size();
            type_into(editor, panel, scope, id, "");
            CHECK(own_fields(editor, guid).root()["damping"].as_f64() == 0.123456789012);
            CHECK(editor.context().undo().size() == before);
        }
        SUBCASE("one arrow key moves by a two-hundredth or the smaller ordinary step") {
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            const auto step = [&](std::string_view field) {
                const std::string row = std::format("/scripts/0/fields/{}", field);
                ImGui::ActivateItemByID(number_in(SCRIPT_SECTION, row, 0).id);
                draw(editor, panel, scope);
                kit_test::key(ImGuiKey_RightArrow, true);
                draw(editor, panel, scope);
                kit_test::key(ImGuiKey_RightArrow, false);
                draw(editor, panel, scope);
                return own_fields(editor, guid).root()[field].as_f64();
            };
            SUBCASE("narrow") {
                CHECK(step("damping") == doctest::Approx(0.12505).epsilon(1.0e-8));
            }
            SUBCASE("wide") {
                CHECK(step("speed") == doctest::Approx(1.05).epsilon(1.0e-8));
            }
        }
    }

    TEST_CASE("inspector_panel - #308 Escape puts back even a script value beyond its range") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Outliers", {{"steps", kind::INT32}, {"amount", kind::DOUBLE}});
        for (auto &field : type.fields) {
            field.meta = core::json::object({{"min", 0}, {"max", 1}});
        }
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Moving");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Outliers"},
          {"fields", core::json::object({{"steps", 2}, {"amount", 2.0}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const std::string_view name : {"steps", "amount"}) {
            CAPTURE(name);
            const auto row = std::format("/scripts/0/fields/{}", name);
            const auto from = centre_of(number_in(SCRIPT_SECTION, row, 0));
            ImGuiIO &io = ImGui::GetIO();
            io.AddMousePosEvent(from.x, from.y);
            draw(editor, panel, scope);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            draw(editor, panel, scope);
            io.AddMousePosEvent(from.x - 60.0f, from.y);
            draw(editor, panel, scope);
            CHECK(own_fields(editor, guid).root()[name].as_f64() <= 1.0);
            kit_test::key(ImGuiKey_Escape, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Escape, false);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            draw(editor, panel, scope);
            CHECK(own_fields(editor, guid).root()[name].as_f64() == 2.0);
        }
    }

    TEST_CASE("inspector_panel - script values with a range slide on a track, in every number type and in lists") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Mixer", {
          {"steps", kind::INT32, "5"},
          {"length", kind::INT64, "50"},
          {"weight", kind::FLOAT, "0.25"},
          {"speed", kind::DOUBLE, "0.5"},
          {"weights", kind::LIST, "[0.25,0.5]", false, kind::DOUBLE},
          {"counts", kind::LIST, "[1,2]", false, kind::INT64},
          {"free", kind::FLOAT, "0.25"},
        });
        type.fields[0].meta = core::json::object({{"min", -10}, {"max", 10}});
        type.fields[1].meta = core::json::object({{"min", 0}, {"max", 100}});
        type.fields[2].meta = core::json::object({{"min", 0}, {"max", 0.3}});
        type.fields[3].meta = core::json::object({{"min", -1}, {"max", 1}});
        type.fields[4].meta = core::json::object({{"min", 0}, {"max", 1}});
        type.fields[5].meta = core::json::object({{"min", 0}, {"max", 8}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Mixer"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto wait = [&] {
            for (int frame = 0; frame < 20; ++frame) {
                draw(editor, panel, scope);
            }
        };
        constexpr std::string_view FIELDS = "/scripts/0/fields/";
        const auto place = [&](std::string_view name, f32 share) {
            const kit::rect bounds = number_in(SCRIPT_SECTION, std::string(FIELDS).append(name), 0).bounds;
            const kit::rect track = kit::arrange_number_track(bounds, 0.0f, kit::current()->tokens());
            REQUIRE_FALSE(track.empty());
            return math::vec2(track.min.x + track.width() * share, bounds.centre().y);
        };
        const auto point = [&](math::vec2 at, bool down) {
            ImGui::GetIO().AddMousePosEvent(at.x, at.y);
            draw(editor, panel, scope);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            draw(editor, panel, scope);
        };
        // From one end of the track past the other, in one press.
        const auto slide = [&](std::string_view name, f32 from, f32 to) {
            const auto before = editor.context().undo().cursor();
            const math::vec2 start = place(name, from);
            const math::vec2 middle = place(name, 0.5f);
            const math::vec2 end = place(name, to);
            point(start, true);
            point(middle, true);
            point(end, true);
            point(end, false);
            CHECK(editor.context().undo().cursor() == before + 1);
            CHECK_FALSE(editor.context().undo().can_redo());
            wait();
        };
        const auto press_at = [&](std::string_view name, f32 share) {
            const math::vec2 at = place(name, share);
            point(at, true);
            point(at, false);
            wait();
        };
        // Drawing the tracks wrote nothing.
        CHECK(own_fields(editor, guid).root().size() == 0);

        SUBCASE("every type to its limits, one Undo a drag") {
            slide("steps", 0.0f, 1.2f);
            CHECK(own_fields(editor, guid).root()["steps"].as_i64() == 10);
            (void) editor.ok("history.undo");
            CHECK_FALSE(own_fields(editor, guid).root().contains("steps"));
            draw(editor, panel, scope);
            slide("steps", 1.0f, -0.2f);
            CHECK(own_fields(editor, guid).root()["steps"].as_i64() == -10);
            slide("length", 0.0f, 1.2f);
            CHECK(own_fields(editor, guid).root()["length"].as_i64() == 100);
            slide("weight", 0.0f, 1.2f);
            CHECK(own_fields(editor, guid).root()["weight"].as_f32() == 0.3f);
            slide("speed", 1.0f, -0.2f);
            CHECK(own_fields(editor, guid).root()["speed"].as_f64() == -1.0);

            // A press alone puts the value where it is on the track, to the pixel.
            for (const std::string_view name : {"steps", "length", "weight", "speed"}) {
                press_at(name, 0.25f);
            }
            const auto own = own_fields(editor, guid);
            CHECK(own.root()["steps"].as_i64() == -5);
            CHECK(own.root()["length"].as_i64() >= 24);
            CHECK(own.root()["length"].as_i64() <= 25);
            CHECK(own.root()["weight"].as_f64() == doctest::Approx(0.075).epsilon(0.04));
            CHECK(own.root()["speed"].as_f64() == doctest::Approx(-0.5).epsilon(0.04));
        }
        SUBCASE("one element of a list") {
            slide("weights/1", 0.0f, 1.2f);
            slide("counts/0", 0.0f, 1.2f);
            const auto own = own_fields(editor, guid);
            CHECK(own.root()["weights"][0].as_f64() == 0.25);
            CHECK(own.root()["weights"][1].as_f64() == 1.0);
            CHECK(own.root()["counts"][0].as_i64() == 8);
            CHECK(own.root()["counts"][1].as_i64() == 2);
        }
        SUBCASE("Reset goes back to the code, and the track follows the code's new limits") {
            slide("weight", 0.0f, 1.2f);
            const std::string row = std::string(FIELDS).append("weight");
            open_field_menu(editor, panel, scope, SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, row);
            REQUIRE(can_choose(RESET_VALUE_ITEM));
            click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
            CHECK_FALSE(own_fields(editor, guid).root().contains("weight"));
            type.fields[2].defaultValue = core::json::document::parse("0.75").value();
            type.fields[2].meta = core::json::object({{"min", 0.5}, {"max", 2}});
            load_script_classes(editor, {type});
            draw(editor, panel, scope);
            CHECK(text_of(number_in(SCRIPT_SECTION, row, 0)) == "0.75");
            CHECK_FALSE(own_fields(editor, guid).root().contains("weight"));
            wait();
            slide("weight", 1.0f, -0.2f);
            CHECK(own_fields(editor, guid).root()["weight"].as_f32() == 0.5f);
        }
        SUBCASE("a Shift click on the track pastes and moves no knob") {
            capture_clipboard();
            gClipboard = "0.125";
            const auto before = editor.context().undo().size();
            shift_click(editor, panel, scope, place("speed", 0.25f), ImGuiMouseButton_Left);
            CHECK(own_fields(editor, guid).root()["speed"].as_f64() == 0.125);
            CHECK(editor.context().undo().size() == before + 1);
        }
        SUBCASE("in Play the running value follows, and stopping puts the old one back") {
            (void) editor.ok("play.start");
            editor.pump(2);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            point(place("weight", 0.0f), true);
            const math::vec2 end = place("weight", 1.2f);
            point(end, true);
            CHECK(kit::current()->edits().holds_value());
            CHECK(own_fields(editor, guid).root()["weight"].as_f32() == 0.3f);
            point(end, false);
            CHECK_FALSE(kit::current()->edits().holds_value());
            CHECK(own_fields(editor, guid).root()["weight"].as_f32() == 0.3f);
            (void) editor.ok("play.stop");
            CHECK_FALSE(own_fields(editor, guid).root().contains("weight"));
        }
        SUBCASE("a number without a range has no track") {
            const math::vec2 at = place("free", 0.75f);
            point(at, true);
            CHECK_FALSE(own_fields(editor, guid).root().contains("free"));
            point(at, false);
            CHECK(kit::current()->edits().owns(number_in(SCRIPT_SECTION, std::string(FIELDS).append("free"), 0).id));
        }
    }

    TEST_CASE("inspector_panel - #308 paste clamps just the requested script value or list and preserves long bits") {
        using kind = scripting::script_field_kind;
        using widget = kit::widget_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Tracks", {
          {"counts", kind::LIST, "[50,2]", false, kind::INT32},
          {"weights", kind::LIST, "[0.25,0.5]", false, kind::DOUBLE},
          {"id", kind::INT64, "1"},
        });
        type.fields[0].meta = core::json::object({{"min", 0}, {"max", 5}});
        type.fields[1].meta = core::json::object({{"min", 0.2}, {"max", 0.8}});
        type.fields[2].meta = core::json::object({{"min", 1}, {"max", 1.0e20}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Track");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Tracks"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        const auto paste = [&](widget control, std::string_view key, std::string_view text) {
            gClipboard = text;
            const std::string row = std::format("/scripts/0/fields/{}", key);
            shift_click(editor, panel, scope, label_at(SCRIPT_SECTION, control, row), ImGuiMouseButton_Left);
        };
        paste(widget::PROPERTY_ROW, "counts/1", "99");
        auto own = own_fields(editor, guid);
        CHECK(own.root()["counts"][0].as_i64() == 50);
        CHECK(own.root()["counts"][1].as_i64() == 5);
        paste(widget::PROPERTY_GROUP, "counts", "[50,-8]");
        own = own_fields(editor, guid);
        CHECK(own.root()["counts"][0].as_i64() == 5);
        CHECK(own.root()["counts"][1].as_i64() == 0);
        paste(widget::PROPERTY_GROUP, "counts", "[1,3.5]");
        CHECK(own_fields(editor, guid).root()["counts"] == own.root()["counts"]);
        paste(widget::PROPERTY_GROUP, "weights", "[0,3]");
        own = own_fields(editor, guid);
        CHECK(own.root()["weights"][0].as_f64() == 0.2);
        CHECK(own.root()["weights"][1].as_f64() == 0.8);
        paste(widget::PROPERTY_ROW, "id", "9007199254740993");
        CHECK(own_fields(editor, guid).root()["id"].as_i64() == 9007199254740993);
        paste(widget::PROPERTY_ROW, "id", "0");
        CHECK(own_fields(editor, guid).root()["id"].as_i64() == 1);
        (void) editor.ok("history.undo");
        CHECK(own_fields(editor, guid).root()["id"].as_i64() == 9007199254740993);
    }

    TEST_CASE("inspector_panel - #308 script ranges skip empty bounds and other field kinds") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Options", {
          {"empty", kind::INT32, "4"},
          {"backwards", kind::DOUBLE, "1.0"},
          {"open", kind::INT64, "1"},
          {"offset", kind::VEC2, "[0,1]"},
          {"mode", kind::ENUM, "12"},
          {"mask", kind::INT32, "6"},
        });
        type.fields[0].meta = core::json::object({{"min", 0.1}, {"max", 0.9}});
        type.fields[1].meta = core::json::object({{"min", 2}, {"max", 1}});
        type.fields[2].meta = core::json::object({{"min", 8}});
        type.fields[3].meta = core::json::object({{"min", 0}, {"max", 1}});
        type.fields[4].meta = core::json::object({
          {"min", 0}, {"max", 1}, {"enumNames", core::json::array({"On"})}, {"enumValues", core::json::array({12})},
        });
        type.fields[5].meta = core::json::object({{"min", 0}, {"max", 1}, {"layerMask", true}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Options");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Options"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const std::string_view key : {"empty", "backwards", "open", "offset"}) {
            const auto row = std::format("/scripts/0/fields/{}", key);
            type_into(editor, panel, scope, number_in(SCRIPT_SECTION, row, 0).id, "-9");
        }
        const auto own = own_fields(editor, guid);
        CHECK(own.root()["empty"].as_i64() == -9);
        CHECK(own.root()["backwards"].as_f64() == -9.0);
        CHECK(own.root()["open"].as_i64() == -9);
        CHECK(own.root()["offset"][0].as_f64() == -9.0);
        const auto *mode = row_in(SCRIPT_SECTION, "/scripts/0/fields/mode");
        REQUIRE(mode != nullptr);
        CHECK(inside(kit::widget_kind::DROPDOWN, mode->bounds) != nullptr);
        capture_clipboard();
        gClipboard = "42";
        const auto label = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/mask");
        shift_click(editor, panel, scope, label, ImGuiMouseButton_Left);
        CHECK(own_fields(editor, guid).root()["mask"].as_i64() == 42);
    }

    TEST_CASE("inspector_panel - #308 script tooltips reach number and vector labels and list headers") {
        using kind = scripting::script_field_kind;
        using widget = kit::widget_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Hints", {
          {"amount", kind::INT32, "1"},
          {"direction", kind::VEC3, "[0,0,0]"},
          {"values", kind::LIST, "[0.25]", false, kind::DOUBLE},
        });
        type.fields[0].meta = core::json::object({{"tooltip", "How many to drop."}});
        type.fields[1].meta = core::json::object({{"tooltip", "Which way to go."}});
        type.fields[2].meta = core::json::object({{"tooltip", "One per slot."}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Hints");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Hints"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto hover = [&](widget control, std::string_view key, std::string_view help) {
            const auto label = label_at(SCRIPT_SECTION, control, std::format("/scripts/0/fields/{}", key));
            ImGui::GetIO().AddMousePosEvent(label.x, label.y);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, panel, scope);
            }
            const auto items = record().items();
            CHECK(std::any_of(items.begin(), items.end(), [&](const kit::record_item &item) {
                return text_of(item) == help;
            }));
        };
        hover(widget::PROPERTY_ROW, "amount", "How many to drop.");
        hover(widget::PROPERTY_ROW, "direction", "Which way to go.");
        hover(widget::PROPERTY_GROUP, "values", "One per slot.");
    }

    TEST_CASE("inspector_panel - #308 a live script list takes bounded key steps and a pin keeps the edit") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Lives", {
          {"counts", kind::LIST, "[1,50]", false, kind::INT32},
          {"secret", kind::INT32, "9", true},
        });
        type.fields[0].meta = core::json::object({{"min", 0}, {"max", 2}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Hero");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Lives"},
          {"fields", core::json::object({{"secret", 90}, {"counts", core::json::array({1, 50})}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view FIRST = "/scripts/0/fields/counts/0";
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/secret") == nullptr);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::ActivateItemByID(number_in(SCRIPT_SECTION, FIRST, 0).id);
        draw(editor, panel, scope);
        for (int press = 0; press < 2; ++press) {
            kit_test::key(ImGuiKey_RightArrow, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_RightArrow, false);
            draw(editor, panel, scope);
            CHECK(own_fields(editor, guid).root()["counts"][0].as_i64() == 2);
        }
        alt_click_row(editor, panel, scope, SCRIPT_SECTION, FIRST);
        REQUIRE(pins(editor).size() == 1);
        (void) editor.ok("play.stop");
        const auto own = own_fields(editor, guid);
        CHECK(own.root()["counts"][0].as_i64() == 2);
        CHECK(own.root()["counts"][1].as_i64() == 50);
        CHECK(own.root()["secret"].as_i64() == 90);
    }

    TEST_CASE("regression - #421 a whole number in a script's double field is edited as a double") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Precise", {
          {"held", kind::DOUBLE},
          {"unset", kind::DOUBLE, "5"},
        })});
        const std::string guid = editor.create_entity("Precise");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Precise"},
          {"fields", core::json::object({{"held", 5}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const std::string_view name : {"held", "unset"}) {
            CAPTURE(name);
            const std::string row = std::format("/scripts/0/fields/{}", name);
            type_into(editor, panel, scope, number_in(SCRIPT_SECTION, row, 0).id, "5.123456789012");
            // Every digit: neither a whole number's field nor one of single precision.
            CHECK(own_fields(editor, guid).root()[name].as_f64() == 5.123456789012);
        }
    }

    TEST_CASE("regression - #421 a script's list has a row per element, and an edit of one leaves the others exact") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Lists", {
          {"counts", kind::LIST, "[3, 5, 8]", false, kind::INT32},
          {"path", kind::LIST, "[[0.5, 1.5, 2.5], [3.5, 4.5, 5.5]]", false, kind::VEC3},
          {"weights", kind::LIST, "[0.123456789012, 5]", false, kind::DOUBLE},
        })});
        const std::string guid = editor.create_entity("Listed");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Lists"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto place = [](std::string_view rest) { return std::format("/scripts/0/fields/{}", rest); };
        // Two or three numbers are no vector where the class says it is a list; a Vector3 in a list still is one.
        for (const std::string_view list : {"counts", "path", "weights"}) {
            CAPTURE(list);
            CHECK(in_section(SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, place(list)) != nullptr);
            CHECK(row_in(SCRIPT_SECTION, place(list)) == nullptr);
        }
        CHECK(text_of(number_in(SCRIPT_SECTION, place("path/1"), 2)) == "5.5");

        drag_number(editor, panel, scope, number_in(SCRIPT_SECTION, place("counts/0"), 0));
        core::json::document own = own_fields(editor, guid);
        REQUIRE(own.root()["counts"].size() == 3);
        CHECK(own.root()["counts"][0].is_integer());
        CHECK(own.root()["counts"][0].as_i64() > 3);
        CHECK(own.root()["counts"][1].is_integer());
        CHECK(own.root()["counts"][1].as_i64() == 5);
        CHECK(own.root()["counts"][2].is_integer());
        CHECK(own.root()["counts"][2].as_i64() == 8);

        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, place("weights/1"), 0).id, "6.123456789012");
        own = own_fields(editor, guid);
        REQUIRE(own.root()["weights"].size() == 2);
        CHECK(own.root()["weights"][0].as_f64() == 0.123456789012);
        CHECK(own.root()["weights"][1].as_f64() == 6.123456789012);

        type_into(editor, panel, scope, number_in(SCRIPT_SECTION, place("path/1"), 1).id, "7.25");
        own = own_fields(editor, guid);
        CHECK(own.root()["path"] == core::json::document::parse("[[0.5, 1.5, 2.5], [3.5, 7.25, 5.5]]").value().root());
    }

    TEST_CASE("regression - #421 a script's int takes no number outside an int's range, alone and in a list") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Ranges", {
          {"big", kind::INT64, "1"},
          {"count", kind::INT32, "1"},
          {"counts", kind::LIST, "[1, 2]", false, kind::INT32},
          {"mode", kind::ENUM, "1"},
        })});
        const std::string guid = editor.create_entity("Ranged");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Ranges"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (const std::string_view name : {"big", "count", "counts/1"}) {
            const std::string row = std::format("/scripts/0/fields/{}", name);
            type_into(editor, panel, scope, number_in(SCRIPT_SECTION, row, 0).id, "5000000000");
        }
        const core::json::document own = own_fields(editor, guid);
        CHECK(own.root()["big"].as_i64() == 5000000000);
        CHECK(own.root()["count"].as_i64() == 2147483647);
        CHECK(own.root()["counts"][0].as_i64() == 1);
        CHECK(own.root()["counts"][1].as_i64() == 2147483647);
        const auto *mode = row_in(SCRIPT_SECTION, "/scripts/0/fields/mode");
        REQUIRE(mode != nullptr);
        CHECK(inside(kit::widget_kind::NUMBER_FIELD, mode->bounds) == nullptr);
        CHECK(inside(kit::widget_kind::DROPDOWN, mode->bounds) == nullptr);
        CHECK_FALSE(own.root().contains("mode"));
    }

    TEST_CASE("regression - #421 an unset list of a script shows no change dot in play until an element changes") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Named", {
          {"names", kind::LIST, R"(["first", "second"])", false, kind::STRING},
        })});
        const std::string guid = editor.create_entity("Named");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Named"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto dot = [](kit::widget_kind row, std::string_view key) {
            const kit::record_item *found = in_section(SCRIPT_SECTION, row, key);
            REQUIRE_MESSAGE(found != nullptr, key);
            return inside(kit::widget_kind::DOT, found->bounds) != nullptr;
        };
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(own_fields(editor, guid).root()["names"].size() == 2);
        CHECK_FALSE(dot(kit::widget_kind::PROPERTY_GROUP, "/scripts/0/fields/names"));
        CHECK_FALSE(dot(kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/names/0"));
        CHECK_FALSE(dot(kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/names/1"));
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid},
          {"path", "script.scripts[0].fields.names"},
          {"value", core::json::array({"first", "last"})},
        }));
        editor.pump(1);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK_FALSE(dot(kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/names/0"));
        CHECK(dot(kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/names/1"));
        (void) editor.ok("play.stop");
    }

    [[nodiscard]] const kit::record_item &script_control(
      std::string_view field,
      kit::widget_kind kind,
      usize index = 0
    ) {
        const auto *row = row_in(SCRIPT_SECTION, std::format("/scripts/0/fields/{}", field));
        REQUIRE(row != nullptr);
        const auto *item = inside(kind, row->bounds, index);
        REQUIRE(item != nullptr);
        return *item;
    }

    [[nodiscard]] u32 choice_id(std::string_view text) {
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW && text_of(item).find(text) != std::string_view::npos) {
                return item.id;
            }
        }
        FAIL("missing choice ", text);
        return 0;
    }

    TEST_CASE("inspector_panel - script paste updates the chosen class alone with its own switch") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        load_script_classes(editor, {declared_class("Other", {{"Count"}}), declared_class("Run", {{"Speed"}})});
        const auto [source, target] = create_pair(editor);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Run"}, {"fields", core::json::object({{"Speed", 7}})},
        }));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", source}, {"type", "script"}, {"script", 0}, {"enabled", false},
        }));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", target}, {"className", "Other"}, {"fields", core::json::object({{"Count", 9}})},
        }));
        (void) editor.ok("script.attach", core::json::object({{"entity", target}, {"className", "Run"}}));
        rig.inspect(source);
        rig.menu(SCRIPT_SECTION);
        SUBCASE("marked") { rig.choose(COPY_VALUES); }
        SUBCASE("one script from Copy as JSON") { rig.choose(inspector_panel::COPY_JSON_ITEM); }
        rig.inspect(target);
        rig.menu(SCRIPT_SECTION);
        CHECK_FALSE(can_choose(PASTE_VALUES));
        CHECK_FALSE(can_choose(PASTE_NEW));
        const auto copied = gClipboard;
        rig.choose(inspector_panel::COPY_JSON_ITEM);
        gClipboard = copied;
        rig.menu("conjure.scripting.script_component[1]");
        const auto cursor = editor.context().undo().cursor();
        rig.choose(PASTE_VALUES);
        const auto after = value_of(editor, target, SCRIPT);
        CHECK(after.root()["scripts"][0]["fields"]["Count"].as_i64() == 9);
        CHECK(after.root()["scripts"][1]["fields"]["Speed"].as_i64() == 7);
        CHECK_FALSE(after.root()["scripts"][1]["enabled"].as_bool(true));
        CHECK(editor.context().undo().cursor() == cursor + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(own_fields(editor, target, 1).root().contains("Speed"));
        CHECK(value_of(editor, target, SCRIPT).root()["scripts"][1]["enabled"].as_bool(true));
    }

    TEST_CASE("inspector_panel - Paste as New counts the script even when disabled or missing") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        register_script_class(editor, "Game.Run", {"Speed"});
        const auto [source, target] = create_pair(editor);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Game.Run"}, {"fields", core::json::object({{"Speed", 7}})},
        }));
        rig.inspect(source);
        rig.menu(SCRIPT_SECTION);
        rig.choose(COPY_VALUES);
        SUBCASE("disabled") {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", source}, {"type", "script"}, {"script", 0}, {"enabled", false},
            }));
        }
        SUBCASE("missing") { load_script_classes(editor, {}); }
        rig.both(source, target);
        rig.menu(TRANSFORM);
        const auto cursor = editor.context().undo().cursor();
        rig.choose(PASTE_NEW);
        CHECK(value_of(editor, source, SCRIPT).root()["scripts"].size() == 1);
        CHECK(own_fields(editor, target).root()["Speed"].as_i64() == 7);
        CHECK(editor.context().undo().cursor() == cursor + 1);
        rig.inspect(source);
        rig.settings();
        CHECK_FALSE(can_choose(PASTE_NEW));
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, target, SCRIPT));
    }

    TEST_CASE("inspector_panel - Paste as New adds a different script beside the existing one") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        load_script_classes(editor, {declared_class("Run", {{"Speed"}}), declared_class("Turn", {{"Angle"}})});
        const auto [source, target] = create_pair(editor);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Run"}, {"fields", core::json::object({{"Speed", 7}})},
        }));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", target}, {"className", "Turn"}, {"fields", core::json::object({{"Angle", 8}})},
        }));
        rig.inspect(source);
        rig.menu(SCRIPT_SECTION);
        rig.choose(COPY_VALUES);
        rig.inspect(target);
        rig.menu(SCRIPT_SECTION);
        CHECK_FALSE(can_choose(PASTE_VALUES));
        rig.choose(PASTE_NEW);
        CHECK(own_fields(editor, target, 0).root()["Angle"].as_i64() == 8);
        CHECK(own_fields(editor, target, 1).root()["Speed"].as_i64() == 7);
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, target, SCRIPT).root()["scripts"].size() == 1);
        CHECK(own_fields(editor, target).root()["Angle"].as_i64() == 8);
    }

    TEST_CASE("inspector_panel - a script paste after reload names retired fields on one line") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        register_script_class(editor, "Run", {"Speed", "Old", "Older"});
        const auto [source, target] = create_pair(editor);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Run"},
          {"fields", core::json::object({{"Speed", 2}, {"Old", 8}, {"Older", 6}})},
        }));
        rig.inspect(source);
        rig.menu(SCRIPT_SECTION);
        rig.choose(COPY_VALUES);
        register_script_class(editor, "Run", {"Speed"});
        rig.inspect(target);
        const testing::log_capture logs;
        rig.settings();
        CHECK_FALSE(logs.contains("Paste skipped fields"));
        rig.choose(PASTE_NEW);
        CHECK(own_fields(editor, target) == core::json::object({{"Speed", 2}}));
        CHECK(logs.contains(core::log_level::WARN, "Paste skipped fields no longer present: Old, Older"));
    }

    TEST_CASE("inspector_panel - script object values travel by guid including lists and never paste local handles") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        using kind = scripting::script_field_kind;
        load_script_classes(editor, {declared_class("Link", {
          {"Target", kind::ENTITY}, {"Links", kind::LIST, "[]", false, kind::ENTITY},
        })});
        const auto [source, target] = create_pair(editor);
        const auto door = editor.create_entity("Door");
        const auto handle = editor.scene().find_guid(uuid_of(door)).to_u64();
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Link"},
          {"fields", core::json::object({{"Target", handle}, {"Links", core::json::array({handle, 0})}})},
        }));
        rig.inspect(source);
        rig.menu(SCRIPT_SECTION);
        SUBCASE("unmarked packed handles cannot cross scenes") {
            rig.choose(inspector_panel::COPY_JSON_ITEM);
            rig.inspect(target);
            rig.settings();
            CHECK_FALSE(can_choose(PASTE_NEW));
        }
        SUBCASE("a script reload must not turn an old packed handle into a number") {
            rig.choose(inspector_panel::COPY_JSON_ITEM);
            load_script_classes(editor, {declared_class("Link", {{"Target", kind::INT64}})});
            rig.inspect(target);
            rig.settings();
            CHECK_FALSE(can_choose(PASTE_NEW));
        }
        SUBCASE("missing in the destination") {
            rig.choose(COPY_VALUES);
            const auto text = clipboard_json();
            CHECK(text.root()["value"]["fields"]["Target"].as_string() == door);
            CHECK(text.root()["value"]["fields"]["Links"][0].as_string() == door);
            (void) editor.ok("entity.destroy", core::json::object({{"entity", door}}));
            rig.inspect(target);
            const testing::log_capture logs;
            rig.settings();
            CHECK_FALSE(logs.contains("Pasted with missing references"));
            rig.choose(PASTE_NEW);
            const auto fields = own_fields(editor, target);
            CHECK(fields.root()["Target"].as_u64() != 0);
            CHECK(fields.root()["Links"][0].as_u64() == fields.root()["Target"].as_u64());
            CHECK(fields.root()["Links"][1].as_u64(1) == 0);
            CHECK(logs.contains(core::log_level::WARN, "Links (" + door + "), Target (" + door + ")"));
            CHECK(text_of(script_control("Target", kit::widget_kind::DROPDOWN)).find("Missing Object") !=
              std::string_view::npos);
        }
        SUBCASE("the target still exists") {
            rig.choose(COPY_VALUES);
            rig.inspect(target);
            rig.settings();
            rig.choose(PASTE_NEW);
            CHECK(own_fields(editor, target).root()["Target"].as_u64() == handle);
        }
    }

    struct script_list_rig {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel{drawers};
        imgui_frame_scope scope{math::vec2(1100.0f, PANEL_SIZE.y + 200.0f)};
        editor_test::ui_kit uiKit;
        std::string guid = {};

        void refresh() {
            draw(editor, panel, scope);
        }

        void start(const scripting::script_class_info &type) {
            load_script_classes(editor, {type});
            guid = editor.create_entity("Scout");
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", type.fullName}}));
            select(editor, guid);
            refresh();
            refresh();
        }

        void numbers() {
            start(declared_class("Game.Squad", {{"Items", scripting::script_field_kind::LIST, "[2,5,8]"}}));
        }

        [[nodiscard]] std::string pair_with_squad() {
            const auto other = editor.create_entity("Other");
            (void) editor.ok("script.attach", core::json::object({{"entity", other}, {"className", "Game.Squad"}}));
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, guid})}}));
            refresh();
            refresh();
            return other;
        }

        [[nodiscard]] core::json::document items() {
            return core::json::document::from_value(own_fields(editor, guid).root()["Items"]);
        }

        void set_items(const core::json::document &values) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "script.scripts[0].fields"},
              {"value", core::json::object({{"Items", values}})},
            }));
        }

        void item_menu(usize index) {
            const auto path = std::format("/scripts/0/fields/Items/{}", index);
            open_field_menu(editor, panel, scope, SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, path);
        }

        void item_action(usize index, std::string_view action) {
            item_menu(index);
            REQUIRE(can_choose(action));
            click_menu_item(editor, panel, scope, action);
        }

        void shift_item(usize index, ImGuiMouseButton button) {
            const auto path = std::format("/scripts/0/fields/Items/{}", index);
            const auto at = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, path);
            shift_click(editor, panel, scope, at, button);
        }

        [[nodiscard]] const kit::record_item &control(usize index, std::string_view key) {
            const auto path = std::format("/scripts/0/fields/Items/{}", index);
            const auto bounds = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, path)).bounds;
            for (const auto &item : record().items()) {
                if (record().key_of(item) == key && bounds.contains(item.bounds.centre())) {
                    return item;
                }
            }
            FAIL("missing list control ", key);
            return CONJURE_REQUIRE_NOT_NULL(record().find("add_item"));
        }

        void add() {
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find("add_item")).id);
        }

        void submit(const char *text) {
            kit_test::type_text(text);
            refresh();
            kit_test::key(ImGuiKey_Enter, true);
            refresh();
            kit_test::key(ImGuiKey_Enter, false);
            refresh();
        }

        void mouse(math::vec2 at, bool down) {
            scope.set_mouse(at, down);
            refresh();
        }

        [[nodiscard]] math::vec2 move_last_to_front() {
            const auto from = control(2, "move_item").bounds.centre();
            const auto target = control(0, "move_item").bounds.min;
            const math::vec2 to(from.x, target.y + 1.0f);
            mouse(from, false);
            mouse(from, true);
            mouse(to, true);
            return to;
        }
    };

    TEST_CASE("inspector_panel - Add supplies an empty item of every script element type") {
        using kind = scripting::script_field_kind;
        for (const auto element : {
          kind::BOOL, kind::INT32, kind::INT64, kind::FLOAT, kind::DOUBLE, kind::STRING, kind::VEC2, kind::VEC3,
          kind::VEC4, kind::QUAT, kind::COLOR, kind::ENTITY, kind::ASSET, kind::ENUM,
        }) {
            CAPTURE(scripting::to_string(element));
            auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[]", false, element}});
            if (element == kind::ASSET) {
                type.fields[0].meta = core::json::object({{"assetType", "conjure.audio.clip"}});
            } else if (element == kind::ENUM) {
                type.fields[0].meta = core::json::object({
                  {"enumNames", core::json::array({"Off", "On"})}, {"enumValues", core::json::array({0, 1})},
                });
            }
            script_list_rig rig = {};
            rig.start(type);
            rig.add();
            const auto added = rig.items();
            REQUIRE(added.root().size() == 1);
            const auto item = added.root()[0];
            if (element == kind::BOOL) {
                CHECK_FALSE(item.as_bool(true));
            } else if (element == kind::ASSET || element == kind::STRING) {
                CHECK(item.is_string());
                CHECK(item.as_string().empty());
            } else if (element == kind::VEC2 || element == kind::VEC3 || element == kind::VEC4 ||
              element == kind::QUAT || element == kind::COLOR) {
                CHECK(item.size() == (element == kind::VEC2 ? 2u : element == kind::VEC3 ? 3u : 4u));
                for (const auto part : item) {
                    CHECK(part.as_f64(1.0) == 0.0);
                }
            } else {
                CHECK(item.as_f64(1.0) == 0.0);
            }
        }
    }

    TEST_CASE("inspector_panel - Add and Remove Item take separate whole list history steps") {
        script_list_rig rig = {};
        rig.numbers();
        const auto before = rig.editor.context().undo().size();
        rig.add();
        CHECK(rig.items() == core::json::array({2, 5, 8, 0}));
        activate(rig.editor, rig.panel, rig.scope, rig.control(1, "remove_item").id);
        CHECK(rig.items() == core::json::array({2, 8, 0}));
        CHECK(rig.editor.context().undo().size() == before + 2);
        (void) rig.editor.ok("history.undo");
        CHECK(rig.items() == core::json::array({2, 5, 8, 0}));
        (void) rig.editor.ok("history.undo");
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        (void) rig.editor.ok("history.redo");
        (void) rig.editor.ok("history.redo");
        CHECK(rig.items() == core::json::array({2, 8, 0}));
    }

    TEST_CASE("inspector_panel - Add opens a closed list for typing with range and item help") {
        using kind = scripting::script_field_kind;
        auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[1]", false, kind::INT32}});
        type.fields[0].meta = core::json::object({{"min", 0}, {"max", 4}, {"tooltip", "How many to drop."}});
        script_list_rig rig = {};
        rig.start(type);
        const auto *group = in_section(SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, "/scripts/0/fields/Items");
        REQUIRE(group != nullptr);
        activate(rig.editor, rig.panel, rig.scope, group->id);
        REQUIRE(script_row_names(SCRIPT_SECTION).empty());
        rig.add();
        rig.submit("17");
        CHECK(rig.items() == core::json::array({1, 4}));
        const auto &number = script_control("Items/1", kit::widget_kind::NUMBER_FIELD);
        const auto point = number.bounds.centre();
        for (int i = 0; i < 60; ++i) {
            rig.mouse(point, false);
        }
        CHECK(std::ranges::any_of(record().items(), [](const kit::record_item &item) {
            return text_of(item) == "How many to drop.";
        }));
    }

    TEST_CASE("inspector_panel - long script lists submit only visible rows and reveal the new text edit") {
        using kind = scripting::script_field_kind;
        auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[]", false, kind::STRING}});
        for (usize i = 0; i < 400; ++i) {
            type.fields[0].defaultValue.push_back("kept");
        }
        script_list_rig rig = {};
        rig.start(type);
        REQUIRE(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/0") != nullptr);
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/399") == nullptr);
        rig.add();
        rig.refresh();
        rig.refresh();
        REQUIRE(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/400") != nullptr);
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/0") == nullptr);
        rig.submit("last");
        const auto values = rig.items();
        CHECK(values.root().size() == 401);
        CHECK(values.root()[399].as_string() == "kept");
        CHECK(values.root()[400].as_string() == "last");
    }

    TEST_CASE("inspector_panel - a scrolled text edit commits to its item before an earlier removal") {
        using kind = scripting::script_field_kind;
        auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[]", false, kind::STRING}});
        for (usize index = 0; index < 400; ++index) {
            type.fields[0].defaultValue.push_back(index == 398 ? "" : "neighbour");
        }
        script_list_rig rig = {};
        rig.start(type);
        const auto scroll = [&](f32 y) {
            ImGui::SetScrollY(const_cast<ImGuiWindow *>(content_window()), y);
            rig.refresh();
            rig.refresh();
        };
        scroll(100000.0f);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/398"));
        const auto id = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::TEXT_FIELD, row.bounds)).id;
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("typed");
        rig.refresh();
        scroll(0.0f);
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/200") == nullptr);
        const auto bin = rig.control(0, "remove_item").bounds.centre();
        rig.mouse(bin, false);
        rig.mouse(bin, true);
        rig.mouse(bin, false);
        scroll(100000.0f);
        const auto values = rig.items();
        REQUIRE(values.root().size() == 399);
        CHECK(values.root()[396].as_string() == "neighbour");
        CHECK(values.root()[397].as_string() == "typed");
        CHECK(values.root()[398].as_string() == "neighbour");
    }

    TEST_CASE("inspector_panel - Stop keeps a pinned list item with the move or bin that shifted it") {
        script_list_rig rig = {};
        rig.numbers();
        auto &editor = rig.editor;
        const auto set = [&](i32 first) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", rig.guid}, {"path", "script.scripts[0].fields"},
              {"value", core::json::object({{"Items", core::json::array({first, 20, 30})}})},
            }));
        };
        set(10);
        (void) editor.ok("play.start");
        editor.pump(2);
        set(5);
        rig.refresh();
        rig.refresh();
        const auto pin = [&](std::string_view path) {
            alt_click_row(editor, rig.panel, rig.scope, SCRIPT_SECTION, path);
            REQUIRE(pins(editor).size() == 1);
            REQUIRE(pins(editor)[0].pointer == path);
        };
        SUBCASE("move the pinned first item to the end") {
            pin("/scripts/0/fields/Items/0");
            const auto from = rig.control(0, "move_item").bounds.centre();
            const math::vec2 to(from.x, rig.control(2, "move_item").bounds.max.y - 1.0f);
            rig.mouse(from, false);
            rig.mouse(from, true);
            rig.mouse(to, true);
            rig.mouse(to, false);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].pointer == "/scripts/0/fields/Items");
            (void) editor.ok("play.stop");
            CHECK(rig.items() == core::json::array({20, 30, 5}));
        }
        SUBCASE("bin before a pin") {
            pin("/scripts/0/fields/Items/1");
            activate(editor, rig.panel, rig.scope, rig.control(0, "remove_item").id);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].pointer == "/scripts/0/fields/Items");
            (void) editor.ok("play.stop");
            CHECK(rig.items() == core::json::array({20, 30}));
        }
        SUBCASE("Add and a later bin leave the pin narrow") {
            pin("/scripts/0/fields/Items/0");
            activate(editor, rig.panel, rig.scope, rig.control(1, "remove_item").id);
            rig.refresh();
            rig.add();
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].pointer == "/scripts/0/fields/Items/0");
            (void) editor.ok("play.stop");
            CHECK(rig.items() == core::json::array({5, 20, 30}));
        }
    }

    TEST_CASE("inspector_panel - replacing a list promotes only pins beyond its new length") {
        script_list_rig rig = {};
        rig.numbers();
        rig.set_items(core::json::array({10, 20, 30, 40}));
        auto &editor = rig.editor;
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        rig.refresh();
        constexpr std::string_view PATH = "/scripts/0/fields/Items";
        const auto item = std::format("{}/3", PATH);
        alt_click_row(editor, rig.panel, rig.scope, SCRIPT_SECTION, item);
        REQUIRE(pins(editor).size() == 1);
        REQUIRE(pins(editor)[0].pointer == item);
        capture_clipboard();
        auto action = PASTE_VALUE_ITEM;
        auto expected = core::json::array({7, 9});
        SUBCASE("paste a shorter list") {
            gClipboard = "[7,9]";
        }
        SUBCASE("reset to a shorter default") {
            action = RESET_VALUE_ITEM;
            expected = core::json::array({2, 5, 8});
        }
        SUBCASE("the pinned index survives a paste") {
            gClipboard = "[4,3,2,1]";
            expected = core::json::array({10, 20, 30, 1});
        }
        open_field_menu(editor, rig.panel, rig.scope, SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, PATH);
        REQUIRE(can_choose(action));
        click_menu_item(editor, rig.panel, rig.scope, action);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == (expected.root().size() == 4 ? std::string_view(item) : PATH));
        (void) editor.ok("play.stop");
        CHECK(rig.items() == expected);
    }

    TEST_CASE("inspector_panel - the first grip drag commits typed text and moves the updated item") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        rig.start(declared_class("Game.Squad", {
          {"Items", kind::LIST, "[1,2,3]", false, kind::FLOAT}, {"Speed", kind::INT32, "1"},
        }));
        bool inList = true;
        SUBCASE("a fractional number in the dragged row") {
            inList = true;
        }
        SUBCASE("a number in another field") {
            inList = false;
        }
        const auto row = inList ? "/scripts/0/fields/Items/2" : "/scripts/0/fields/Speed";
        ImGui::ActivateItemByID(number_in(SCRIPT_SECTION, row, 0).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text(inList ? "3.1" : "12");
        rig.refresh();
        REQUIRE(own_fields(rig.editor, rig.guid).root().size() == 0);
        const auto to = rig.move_last_to_front();
        const auto typed = own_fields(rig.editor, rig.guid);
        if (inList) {
            REQUIRE(typed.root()["Items"][2].as_f32() == 3.1f);
        } else {
            REQUIRE(typed.root()["Speed"].as_i64() == 12);
        }
        const auto before = rig.editor.context().undo().size();
        rig.mouse(to, false);
        const auto moved = rig.items();
        REQUIRE(moved.root().size() == 3);
        CHECK(moved.root()[0].as_f32() == (inList ? 3.1f : 3.0f));
        CHECK(moved.root()[1].as_f32() == 1.0f);
        CHECK(moved.root()[2].as_f32() == 2.0f);
        CHECK(rig.editor.context().undo().size() == before + 1);
        (void) rig.editor.ok("history.undo");
        CHECK(own_fields(rig.editor, rig.guid) == typed);
    }

    TEST_CASE("inspector_panel - a running script can change the list without an editor revision during a drag") {
        script_list_rig rig = {};
        rig.numbers();
        auto &editor = rig.editor;
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        rig.refresh();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto scripts = runtime.scripts_of(editor.scene().find_guid(uuid_of(rig.guid)));
        REQUIRE(scripts.size() == 1);
        const auto from = rig.control(2, "move_item").bounds.centre();
        const math::vec2 to(from.x, rig.control(0, "move_item").bounds.min.y + 1.0f);
        rig.mouse(from, false);
        rig.mouse(from, true);
        auto next = core::json::array({2, 5, 9});
        SUBCASE("resized between press and snapshot") {
            next = core::json::array({2, 5, 8, 9});
        }
        SUBCASE("same length after the snapshot") {
            rig.mouse(to, true);
        }
        const auto revision = editor.context().revision();
        CONJURE_REQUIRE_OK(runtime.set_field(scripts[0], scripting::script_name_hash("Items"), next.root()));
        REQUIRE(editor.context().revision() == revision);
        REQUIRE(rig.items() == next);
        rig.mouse(to, true);
        rig.mouse(to, false);
        CHECK(rig.items() == next);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a pending item number survives a timer but not a resized list") {
        script_list_rig rig = {};
        rig.numbers();
        rig.set_items(core::json::array({2, 5, 8}));
        auto &editor = rig.editor;
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        rig.refresh();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto scripts = runtime.scripts_of(editor.scene().find_guid(uuid_of(rig.guid)));
        REQUIRE(scripts.size() == 1);
        ImGui::ActivateItemByID(number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/1", 0).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("6");
        rig.refresh();
        REQUIRE(rig.items() == core::json::array({2, 5, 8}));
        auto next = core::json::array({2, 4, 8});
        SUBCASE("the game updates the number being edited") {}
        SUBCASE("the game removes the first item") {
            next = core::json::array({5, 8});
        }
        SUBCASE("the game inserts a first item") {
            next = core::json::array({9, 2, 5, 8});
        }
        CONJURE_REQUIRE_OK(runtime.set_field(scripts[0], scripting::script_name_hash("Items"), next.root()));
        rig.refresh();
        REQUIRE(rig.items() == next);
        kit_test::key(ImGuiKey_Enter, true);
        rig.refresh();
        kit_test::key(ImGuiKey_Enter, false);
        rig.refresh();
        CHECK(rig.items() == (next.root().size() == 3 ? core::json::array({2, 6, 8}) : next));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a same-size swap on the grip press cancels the move") {
        script_list_rig rig = {};
        rig.numbers();
        rig.set_items(core::json::array({2, 5, 8}));
        auto &editor = rig.editor;
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        rig.refresh();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto scripts = runtime.scripts_of(editor.scene().find_guid(uuid_of(rig.guid)));
        REQUIRE(scripts.size() == 1);
        REQUIRE(rig.items() == core::json::array({2, 5, 8}));
        const auto from = rig.control(2, "move_item").bounds.centre();
        const math::vec2 to(from.x, rig.control(0, "move_item").bounds.min.y + 1.0f);
        rig.mouse(from, false);
        rig.mouse(from, true);
        const auto swapped = core::json::array({2, 8, 5});
        const auto revision = editor.context().revision();
        CONJURE_REQUIRE_OK(runtime.set_field(scripts[0], scripting::script_name_hash("Items"), swapped.root()));
        REQUIRE(editor.context().revision() == revision);
        REQUIRE(rig.items() == swapped);
        rig.mouse(to, true);
        rig.mouse(to, false);
        CHECK(rig.items() == swapped);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - moving a script item commits only on release and undoes in one step") {
        script_list_rig rig = {};
        rig.numbers();
        const auto before = rig.editor.context().undo().size();
        const auto to = rig.move_last_to_front();
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        CHECK(rig.editor.context().undo().size() == before);
        rig.mouse(to, false);
        CHECK(rig.items() == core::json::array({8, 2, 5}));
        CHECK(rig.editor.context().undo().size() == before + 1);
        (void) rig.editor.ok("history.undo");
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        (void) rig.editor.ok("history.redo");
        CHECK(rig.items() == core::json::array({8, 2, 5}));
    }

    TEST_CASE("inspector_panel - the lower boundary moves to the end and the source boundary does nothing") {
        script_list_rig rig = {};
        rig.numbers();
        const auto before = rig.editor.context().undo().size();
        const auto first = rig.control(0, "move_item").bounds;
        const auto last = rig.control(2, "move_item").bounds;
        const auto from = first.centre();
        const auto drag = [&](f32 y) {
            const math::vec2 to(from.x, y);
            rig.mouse(from, false);
            rig.mouse(from, true);
            rig.mouse(to, true);
            rig.mouse(to, false);
        };
        drag(first.max.y - 1.0f);
        CHECK(rig.editor.context().undo().size() == before);
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        drag(last.max.y - 1.0f);
        CHECK(rig.items() == core::json::array({5, 8, 2}));
        CHECK(rig.editor.context().undo().size() == before + 1);
    }

    TEST_CASE("inspector_panel - a cancelled or stale list drag cannot write its snapshot") {
        script_list_rig rig = {};
        rig.numbers();
        const auto to = rig.move_last_to_front();
        SUBCASE("Escape") {
            kit_test::key(ImGuiKey_Escape, true);
            rig.mouse(to, true);
            kit_test::key(ImGuiKey_Escape, false);
        }
        SUBCASE("the list changed") {
            (void) rig.editor.ok("component.set", core::json::object({
              {"entity", rig.guid}, {"path", "script.scripts[0].fields"},
              {"value", core::json::object({{"Items", core::json::array({9})}})},
            }));
            REQUIRE(rig.items() == core::json::array({9}));
        }
        SUBCASE("another owner") {
            const auto other = rig.editor.create_entity("Other");
            (void) rig.editor.ok("script.attach", core::json::object({{"entity", other}, {"className", "Game.Squad"}}));
            select(rig.editor, other);
            rig.guid = other;
        }
        const auto fields = own_fields(rig.editor, rig.guid);
        const auto steps = rig.editor.context().undo().size();
        rig.mouse(to, false);
        CHECK(own_fields(rig.editor, rig.guid) == fields);
        CHECK(rig.editor.context().undo().size() == steps);
    }

    TEST_CASE("inspector_panel - a held grip scrolls a long list and the original item still moves") {
        auto type = declared_class("Game.Squad", {{"Items", scripting::script_field_kind::LIST, "[]"}});
        for (i32 i = 0; i < 400; ++i) {
            type.fields[0].defaultValue.push_back(i);
        }
        script_list_rig rig = {};
        rig.start(type);
        // Start with the first grip near the top. Forty frames scroll about nine rows, which can
        // otherwise leave the headings above this list still in view.
        const auto *content = content_window();
        const auto top = rig.control(0, "move_item").bounds.min.y;
        ImGui::SetScrollY(const_cast<ImGuiWindow *>(content), top - content->InnerClipRect.Min.y - 2.0f);
        rig.refresh();
        rig.refresh();
        const auto visible = script_row_names(SCRIPT_SECTION).size();
        REQUIRE(visible > 2);
        REQUIRE(visible < 400);
        const auto first = rig.control(0, "move_item").bounds.centre();
        const auto scroll = content->Scroll.y;
        rig.mouse(first, false);
        rig.mouse(first, true);
        // carry uses a strict inequality. The last row can start exactly one stride from the edge.
        const math::vec2 edge(first.x, content->InnerClipRect.Max.y - 2.0f);
        for (i32 frame = 0; frame < 40; ++frame) {
            rig.mouse(edge, true);
        }
        REQUIRE(content->Scroll.y > scroll);
        REQUIRE(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/0") == nullptr);
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        rig.mouse(edge, false);
        const auto after = rig.items();
        REQUIRE(after.root().size() == 400);
        CHECK(after.root()[0].as_i64() == 1);
        CHECK(after.root()[visible].as_i64() == static_cast<i64>(visible + 1));
        CHECK(std::count_if(after.root().begin(), after.root().end(), [](const auto &item) {
            return item.as_i64() == 0;
        }) == 1);
    }

    TEST_CASE("inspector_panel - unequal lists show one dash and no items to edit") {
        script_list_rig rig = {};
        rig.numbers();
        const auto first = rig.editor.create_entity("First");
        (void) rig.editor.ok("script.attach", core::json::object({
          {"entity", first}, {"className", "Game.Squad"},
          {"fields", core::json::object({{"Items", core::json::array({7})}})},
        }));
        (void) rig.editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, rig.guid})}}));
        rig.refresh();
        rig.refresh();
        // An item of the last object's list has no counterpart in the other, so neither can be edited by its place.
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"Items"});
        CHECK(record().find("add_item") == nullptr);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items"));
        const auto &field = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::TEXT_FIELD, row.bounds));
        CHECK(text_of(field).empty());
        const auto before = rig.editor.context().undo().size();
        type_into(rig.editor, rig.panel, rig.scope, field.id, "[1]");
        CHECK(rig.editor.context().undo().size() == before);
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        CHECK(own_fields(rig.editor, first).root()["Items"] == core::json::array({7}).root());
    }

    TEST_CASE("inspector_panel - Tab keeps the next shared item after committing the first") {
        script_list_rig rig = {};
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        rig.numbers();
        const auto other = rig.pair_with_squad();
        bool refused = false;
        SUBCASE("the first number was accepted") {}
        SUBCASE("the first number was rolled back") {
            rig.editor.context().undo().set_size_limit(1);
            refused = true;
        }
        const auto first = number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/0", 0).id;
        const auto second = number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/1", 0).id;
        ImGui::ActivateItemByID(first);
        auto &imgui = *ImGui::GetCurrentContext();
        imgui.NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("11");
        rig.refresh();
        // Tab may also visit the Remove button on the way to the next number.
        for (int press = 0; press < 4 && imgui.NavId != second; ++press) {
            kit_test::key(ImGuiKey_Tab, true);
            rig.refresh();
            kit_test::key(ImGuiKey_Tab, false);
            rig.refresh();
        }
        rig.refresh();
        REQUIRE(imgui.NavId == second);
        CHECK(number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/1", 0).id == second);
        if (refused) {
            CHECK(rig.editor.log().contains(core::log_level::WARN, "The change exceeds the Undo budget."));
            CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
            CHECK_FALSE(own_fields(rig.editor, other).root().contains("Items"));
        } else {
            CHECK(rig.items() == core::json::array({11, 5, 8}));
            CHECK(own_fields(rig.editor, other).root()["Items"] == rig.items().root());
        }
    }

    TEST_CASE("inspector_panel - a shared grip press keeps the rounded item it just committed") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        rig.start(declared_class("Game.Squad", {{"Items", kind::LIST, "[1,2,3]", false, kind::FLOAT}}));
        const auto other = rig.pair_with_squad();
        const auto id = number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/2", 0).id;
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("3.1");
        rig.refresh();
        const auto to = rig.move_last_to_front();
        REQUIRE(rig.items().root()[2].as_f32() == 3.1f);
        CHECK(number_in(SCRIPT_SECTION, "/scripts/0/fields/Items/2", 0).id == id);
        rig.mouse(to, false);
        const auto moved = rig.items();
        CHECK(moved.root()[0].as_f32() == 3.1f);
        CHECK(moved.root()[1].as_f32() == 1.0f);
        CHECK(moved.root()[2].as_f32() == 2.0f);
        CHECK(own_fields(rig.editor, other).root()["Items"] == moved.root());
        (void) rig.editor.ok("history.undo");
        CHECK(rig.items().root()[2].as_f32() == 3.1f);
        CHECK(own_fields(rig.editor, other).root()["Items"] == rig.items().root());
    }

    TEST_CASE("inspector_panel - a secondary list changed after comparison refuses the whole edit") {
        script_list_rig rig = {};
        rig.numbers();
        const auto other = rig.pair_with_squad();
        auto &context = rig.editor.context();
        u64 scope = 0;
        inspector_selection selection = {};
        REQUIRE(selection.prepare(context, scope));
        const auto scripts = selection.scripts();
        REQUIRE(scripts.size() == 1);
        constexpr std::string_view BASE = "/scripts/0/fields";
        auto &values = CONJURE_REQUIRE_NOT_NULL(selection.read_script(context, scripts.front(), BASE.size()));
        const script_edit edit{.script = scripts.front(), .shown = values.samples[values.primary]};
        values.replace("script.scripts[0].fields.Items[0]", "/scripts/0/fields/Items/0",
          core::json::init_value(9).to_document());
        (void) rig.editor.ok("component.set", core::json::object({
          {"entity", other}, {"path", "script.scripts[0].fields"},
          {"value", core::json::object({{"Items", core::json::array({3, 5, 8})}})},
        }));
        const auto before = context.undo().cursor();
        CHECK_FALSE(selection.apply_script(context, edit));
        CHECK(context.undo().cursor() == before);
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        CHECK(own_fields(rig.editor, other).root()["Items"][0].as_i64() == 3);
    }

    TEST_CASE("inspector_panel - a shared item edit belongs to the list it began in") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        rig.start(declared_class("Game.Squad", {{"Items", kind::LIST, R"(["","blue"])", false, kind::STRING}}));
        const auto other = rig.pair_with_squad();
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/0"));
        const auto id = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::TEXT_FIELD, row.bounds)).id;
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("gold");
        rig.refresh();
        const auto swapItems = [&](const std::string &target) {
            (void) rig.editor.ok("component.set", core::json::object({
              {"entity", target}, {"path", "script.scripts[0].fields"},
              {"value", core::json::object({{"Items", core::json::array({"blue", ""})}})},
            }));
        };
        bool changed = false;
        SUBCASE("both lists have the same new order") {
            swapItems(other);
            swapItems(rig.guid);
            changed = true;
        }
        SUBCASE("only the secondary list changed") {
            swapItems(other);
            changed = true;
        }
        SUBCASE("the original lists are still there") {}
        const auto depth = rig.editor.context().undo().cursor();
        rig.refresh();
        kit_test::key(ImGuiKey_Enter, true);
        rig.refresh();
        kit_test::key(ImGuiKey_Enter, false);
        rig.refresh();
        if (changed) {
            CHECK(rig.editor.context().undo().cursor() == depth);
            CHECK(own_fields(rig.editor, other).root()["Items"][0].as_string() == "blue");
        } else {
            CHECK(rig.editor.context().undo().cursor() == depth + 1);
            CHECK(rig.items() == core::json::array({"gold", "blue"}));
        }
    }

    TEST_CASE("inspector_panel - pending numeric text follows the declaration through reload") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        const auto build = [](kind scalar, kind element) {
            return declared_class("Game.Squad", {
              {"Speed", scalar, "1"}, {"Items", kind::LIST, "[2,5]", false, element},
            });
        };
        rig.start(build(kind::INT32, kind::INT32));
        const auto other = rig.pair_with_squad();
        bool list = false;
        bool keep = false;
        SUBCASE("new scalar kind") {}
        SUBCASE("new item kind") {
            list = true;
        }
        SUBCASE("unchanged declaration") {
            keep = true;
        }
        const auto path = list ? "/scripts/0/fields/Items/0" : "/scripts/0/fields/Speed";
        const auto id = number_in(SCRIPT_SECTION, path, 0).id;
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        rig.refresh();
        rig.refresh();
        kit_test::type_text("42");
        rig.refresh();
        const auto depth = rig.editor.context().undo().cursor();
        load_script_classes(rig.editor, {build(keep || list ? kind::INT32 : kind::INT64,
          list ? kind::INT64 : kind::INT32)});
        rig.refresh();
        CHECK((number_in(SCRIPT_SECTION, path, 0).id == id) == keep);
        kit_test::key(ImGuiKey_Enter, true);
        rig.refresh();
        kit_test::key(ImGuiKey_Enter, false);
        rig.refresh();
        CHECK(rig.editor.context().undo().cursor() == depth + (keep ? 1u : 0u));
        for (const auto &target : {other, rig.guid}) {
            const auto fields = own_fields(rig.editor, target);
            CHECK_FALSE(fields.root().contains("Items"));
            CHECK(fields.root()["Speed"].as_i64(1) == (keep ? 42 : 1));
        }
    }

    TEST_CASE("inspector_panel - a list paste belongs to the objects under the press") {
        script_list_rig rig = {};
        rig.numbers();
        const auto first = rig.pair_with_squad();
        const auto next = rig.pair_with_squad();
        auto kind = kit::widget_kind::PROPERTY_GROUP;
        SUBCASE("equal lists") {}
        SUBCASE("different lists") {
            (void) rig.editor.ok("component.set", core::json::object({
              {"entity", rig.guid}, {"path", "script.scripts[0].fields"},
              {"value", core::json::object({{"Items", core::json::array({1})}})},
            }));
            kind = kit::widget_kind::PROPERTY_ROW;
            rig.refresh();
        }
        capture_clipboard();
        gClipboard = "[3,4,5]";
        const auto depth = rig.editor.context().undo().cursor();
        const auto at = label_at(SCRIPT_SECTION, kind, "/scripts/0/fields/Items");
        kit_test::key(ImGuiMod_Shift, true);
        rig.mouse(at, false);
        rig.mouse(at, true);
        (void) rig.editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, rig.guid})}}));
        rig.mouse(at, false);
        kit_test::key(ImGuiMod_Shift, false);
        rig.refresh();
        CHECK(rig.editor.context().undo().cursor() == depth);
        CHECK_FALSE(own_fields(rig.editor, first).root().contains("Items"));
        CHECK_FALSE(own_fields(rig.editor, next).root().contains("Items"));
        shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Left);
        CHECK(rig.items() == core::json::array({3, 4, 5}));
        CHECK(own_fields(rig.editor, first).root()["Items"].size() == 3);
    }

    TEST_CASE("inspector_panel - a list Copy and Paste menu closes on a different object") {
        script_list_rig rig = {};
        rig.numbers();
        const auto next = rig.editor.create_entity("Other");
        (void) rig.editor.ok("script.attach", core::json::object({{"entity", next}, {"className", "Game.Squad"}}));
        capture_clipboard();
        gClipboard = "[4,8]";
        constexpr auto GROUP = kit::widget_kind::PROPERTY_GROUP;
        open_field_menu(rig.editor, rig.panel, rig.scope, SCRIPT_SECTION, GROUP, "/scripts/0/fields/Items");
        REQUIRE(can_choose(PASTE_VALUE_ITEM));
        select(rig.editor, next);
        rig.refresh();
        CHECK(menu_item(COPY_VALUE_ITEM) == nullptr);
        CHECK(menu_item(PASTE_VALUE_ITEM) == nullptr);
    }

    TEST_CASE("inspector_panel - item actions use the field value and Add default for every script type") {
        using kind = scripting::script_field_kind;
        struct example {
            kind element = kind::BOOL;
            std::string_view source = {};
            std::string_view empty = {};
        };
        // A list longer than the declaration. Reset has no class value for the second slot.
        for (const auto &sample : {
          example{kind::BOOL, "true", "false"},
          example{kind::INT32, "-5", "0"},
          example{kind::INT64, "5000000000", "0"},
          example{kind::FLOAT, "1.5", "0.0"},
          example{kind::DOUBLE, "-1.125", "0.0"},
          example{kind::STRING, R"("red \"hat\"")", R"("")"},
          example{kind::VEC2, "[3,4]", "[0,0]"},
          example{kind::VEC3, "[1,2,3]", "[0,0,0]"},
          example{kind::VEC4, "[4,3,2,1]", "[0,0,0,0]"},
          example{kind::COLOR, "[1,0.25,0,0.5]", "[0,0,0,0]"},
          example{kind::QUAT, "[0,0,0,1]", "[0,0,0,0]"},
          example{kind::ENUM, "7", "0"},
          example{kind::ASSET, R"("44112233-4455-6677-8899-aabbccddeeff")", R"("")"},
          example{kind::ENTITY, "", "0"},
        }) {
            CAPTURE(scripting::to_string(sample.element));
            auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[]", false, sample.element}});
            if (sample.element == kind::ENUM) {
                type.fields[0].meta = core::json::object({
                  {"enumNames", core::json::array({"Off", "On"})}, {"enumValues", core::json::array({0, 7})},
                });
            } else if (sample.element == kind::ASSET) {
                type.fields[0].meta = core::json::object({{"assetType", "conjure.audio.clip"}});
            }
            script_list_rig rig = {};
            rig.start(type);
            const auto target = rig.editor.scene().find_guid(uuid_of(rig.guid));
            const std::string source = sample.element == kind::ENTITY ?
              std::to_string(target.to_u64()) : std::string(sample.source);
            const auto parsed = core::json::document::parse(std::format("[{},{}]", source, sample.empty));
            CONJURE_REQUIRE_OK(parsed);
            const auto &original = parsed.value();
            rig.set_items(original);
            rig.refresh();
            REQUIRE(same_json_value(rig.items().root(), original.root()));
            capture_clipboard();
            const auto depth = rig.editor.context().undo().cursor();
            rig.item_action(0, COPY_VALUE_ITEM);
            CHECK(same_json_value(clipboard_json().root(), original.root()[0]));
            CHECK(rig.editor.context().undo().cursor() == depth);
            rig.item_action(1, PASTE_VALUE_ITEM);
            const auto after = rig.items();
            REQUIRE(after.root().size() == 2);
            CHECK(same_json_value(after.root()[0], original.root()[0]));
            CHECK(same_json_value(after.root()[1], original.root()[0]));
            CHECK(rig.editor.context().undo().cursor() == depth + 1);
            rig.item_action(1, RESET_VALUE_ITEM);
            CHECK(same_json_value(rig.items().root(), original.root()));
            CHECK(rig.editor.context().undo().cursor() == depth + 2);
        }
    }

    TEST_CASE("inspector_panel - list item shortcuts and Reset honour the indexed default and one Undo each") {
        script_list_rig rig = {};
        rig.numbers();
        capture_clipboard();
        const auto depth = rig.editor.context().undo().cursor();
        rig.shift_item(2, ImGuiMouseButton_Right);
        CHECK(clipboard_json().root().as_i64() == 8);
        rig.shift_item(1, ImGuiMouseButton_Left);
        CHECK(rig.items() == core::json::array({2, 8, 8}));
        CHECK(rig.editor.context().undo().cursor() == depth + 1);
        gClipboard = "10";
        rig.shift_item(0, ImGuiMouseButton_Left);
        rig.item_action(1, RESET_VALUE_ITEM);
        CHECK(rig.items() == core::json::array({10, 5, 8}));
        CHECK(rig.editor.context().undo().cursor() == depth + 3);
        (void) rig.editor.ok("history.undo");
        CHECK(rig.items() == core::json::array({10, 8, 8}));
        (void) rig.editor.ok("history.undo");
        CHECK(rig.items() == core::json::array({2, 8, 8}));
        (void) rig.editor.ok("history.redo");
        CHECK(rig.items() == core::json::array({10, 8, 8}));
        (void) rig.editor.ok("history.redo");
        CHECK(rig.items() == core::json::array({10, 5, 8}));
    }

    TEST_CASE("inspector_panel - list item Paste clamps just its own number and refuses incompatible values") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[20,1,8]"}});
        type.fields[0].meta = core::json::object({{"min", -2}, {"max", 7}});
        rig.start(type);
        capture_clipboard();
        gClipboard = "100";
        rig.shift_item(1, ImGuiMouseButton_Left);
        CHECK(rig.items() == core::json::array({20, 7, 8}));
        const auto depth = rig.editor.context().undo().cursor();
        for (const auto *invalid : {"[1,2]", "1.5", "false", "not JSON"}) {
            gClipboard = invalid;
            rig.shift_item(1, ImGuiMouseButton_Left);
            CHECK(rig.items() == core::json::array({20, 7, 8}));
            CHECK(rig.editor.context().undo().cursor() == depth);
        }
        gClipboard = "[4,5,6]";
        rig.item_menu(1);
        CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
    }

    TEST_CASE("inspector_panel - integer Paste checks the script width before editing either list") {
        using kind = scripting::script_field_kind;
        for (const auto element : {kind::INT64, kind::INT32, kind::ENUM}) {
            CAPTURE(scripting::to_string(element));
            const bool wide = element == kind::INT64;
            script_list_rig rig = {};
            auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[1,2]", false, element}});
            if (element == kind::ENUM) {
                // Without its values an enum's row is read-only, and no paste would reach the width check.
                type.fields[0].meta = core::json::object({
                  {"enumNames", core::json::array({"One", "Two"})}, {"enumValues", core::json::array({1, 2})},
                });
            }
            rig.start(type);
            const auto other = rig.pair_with_squad();
            capture_clipboard();
            const auto depth = rig.editor.context().undo().cursor();
            gClipboard = wide ? "9223372036854775808" : "2147483648";
            rig.shift_item(0, ImGuiMouseButton_Left);
            gClipboard = wide ? "[2,-9223372036854777856]" : "[2,-2147483649]";
            const auto at = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, "/scripts/0/fields/Items");
            shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Left);
            CHECK(rig.editor.context().undo().cursor() == depth);
            for (const auto &target : {other, rig.guid}) {
                CHECK_FALSE(own_fields(rig.editor, target).root().contains("Items"));
            }
            gClipboard = wide ? "[-9223372036854775808,9223372036854775807]" : "[-2147483648,2147483647]";
            shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Left);
            CHECK(rig.editor.context().undo().cursor() == depth + 1);
            for (const auto &target : {other, rig.guid}) {
                CHECK(own_fields(rig.editor, target).root()["Items"] == clipboard_json().root());
            }
        }
    }

    TEST_CASE("inspector_panel - integer Paste refuses overflow before a script range can hide it") {
        using kind = scripting::script_field_kind;
        for (const auto element : {kind::INT64, kind::INT32}) {
            script_list_rig rig = {};
            auto type = declared_class("Game.Squad", {{"Items", kind::LIST, "[1]", false, element}});
            type.fields[0].meta = core::json::object({{"min", 0}, {"max", 7}});
            rig.start(type);
            capture_clipboard();
            const auto depth = rig.editor.context().undo().cursor();
            gClipboard = element == kind::INT64 ? "9223372036854775808" : "2147483648";
            rig.shift_item(0, ImGuiMouseButton_Left);
            CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
            CHECK(rig.editor.context().undo().cursor() == depth);
            gClipboard = "8";
            rig.shift_item(0, ImGuiMouseButton_Left);
            CHECK(rig.items() == core::json::array({7}));
        }
    }

    TEST_CASE("inspector_panel - an item of equal lists changes together and stops at the first difference") {
        script_list_rig rig = {};
        rig.numbers();
        const auto other = rig.pair_with_squad();
        capture_clipboard();
        gClipboard = "26";
        const auto depth = rig.editor.context().undo().cursor();
        rig.item_menu(1);
        CHECK_FALSE(can_choose(COPY_VALUE_ITEM));
        REQUIRE(can_choose(PASTE_VALUE_ITEM));
        click_menu_item(rig.editor, rig.panel, rig.scope, PASTE_VALUE_ITEM);
        const auto same = [&] {
            for (const auto &target : {other, rig.guid}) {
                const auto fields = own_fields(rig.editor, target);
                CHECK(fields.root()["Items"] == core::json::array({2, 26, 8}).root());
            }
        };
        same();
        CHECK(rig.editor.context().undo().cursor() == depth + 1);
        rig.item_action(1, RESET_VALUE_ITEM);
        for (const auto &target : {other, rig.guid}) {
            CHECK_FALSE(own_fields(rig.editor, target).root().contains("Items"));
        }
        CHECK(rig.editor.context().undo().cursor() == depth + 2);
        (void) rig.editor.ok("history.undo");
        same();
        rig.refresh();
        rig.item_menu(1);
        rig.set_items(core::json::array({9, 26, 8}));
        rig.refresh();
        CHECK(row_in(SCRIPT_SECTION, "/scripts/0/fields/Items/1") == nullptr);
        CHECK(menu_item(RESET_VALUE_ITEM) == nullptr);
        CHECK(own_fields(rig.editor, other).root()["Items"][0].as_i64() == 2);
    }

    TEST_CASE("inspector_panel - an item menu retires with the original list and attachment") {
        script_list_rig rig = {};
        rig.numbers();
        const auto other = rig.editor.create_entity("Other");
        capture_clipboard();
        gClipboard = "91";
        rig.item_menu(1);
        REQUIRE(can_choose(PASTE_VALUE_ITEM));
        SUBCASE("reordered with the same middle item") {
            rig.set_items(core::json::array({8, 5, 2}));
        }
        SUBCASE("removed before this index") {
            rig.set_items(core::json::array({5, 8}));
        }
        SUBCASE("selected away and back between draws") {
            select(rig.editor, other);
            select(rig.editor, rig.guid);
        }
        SUBCASE("reloaded with the same declaration") {
            load_script_classes(rig.editor, {declared_class("Game.Squad", {
              {"Items", scripting::script_field_kind::LIST, "[2,5,8]"},
            })});
        }
        const auto depth = rig.editor.context().undo().cursor();
        rig.refresh();
        CHECK(menu_item(COPY_VALUE_ITEM) == nullptr);
        CHECK(menu_item(PASTE_VALUE_ITEM) == nullptr);
        CHECK(menu_item(RESET_VALUE_ITEM) == nullptr);
        CHECK(rig.editor.context().undo().cursor() == depth);
    }

    TEST_CASE("inspector_panel - held list shortcuts never follow a row to its replacement") {
        script_list_rig rig = {};
        rig.numbers();
        (void) rig.editor.ok("play.start");
        rig.editor.pump(2);
        rig.refresh();
        rig.refresh();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(rig.editor.context().scripting());
        const auto entity = rig.editor.scene().find_guid(uuid_of(rig.guid));
        const auto scripts = runtime.scripts_of(entity);
        REQUIRE(scripts.size() == 1);
        capture_clipboard();
        gClipboard = "41";
        auto button = ImGuiMouseButton_Left;
        SUBCASE("paste") {}
        SUBCASE("copy") {
            button = ImGuiMouseButton_Right;
        }
        const auto at = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/Items/1");
        auto &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        kit_test::key(ImGuiMod_Shift, true);
        rig.refresh();
        io.AddMouseButtonEvent(button, true);
        rig.refresh();
        const auto replacement = core::json::array({8, 2, 5});
        const auto revision = rig.editor.context().revision();
        CONJURE_REQUIRE_OK(runtime.set_field(scripts[0], scripting::script_name_hash("Items"), replacement.root()));
        REQUIRE(rig.editor.context().revision() == revision);
        REQUIRE(rig.items() == replacement);
        const auto depth = rig.editor.context().undo().cursor();
        io.AddMouseButtonEvent(button, false);
        rig.refresh();
        kit_test::key(ImGuiMod_Shift, false);
        rig.refresh();
        CHECK(gClipboard == "41");
        CHECK(rig.items() == replacement);
        CHECK(rig.editor.context().undo().cursor() == depth);
        (void) rig.editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - held item Paste does not move to an identical list at the same script slot") {
        script_list_rig rig = {};
        rig.numbers();
        auto &editor = rig.editor;
        using kind = scripting::script_field_kind;
        load_script_classes(editor, {
          declared_class("Game.Squad", {{"Items", kind::LIST, "[2,5,8]"}}),
          declared_class("Game.Team", {{"Items", kind::LIST, "[2,5,8]"}}),
        });
        (void) editor.ok("script.attach", core::json::object({{"entity", rig.guid}, {"className", "Game.Team"}}));
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        rig.refresh();
        capture_clipboard();
        gClipboard = "67";
        const auto at = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_ROW, "/scripts/0/fields/Items/0");
        kit_test::key(ImGuiMod_Shift, true);
        rig.mouse(at, false);
        rig.mouse(at, true);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = editor.scene().find_guid(uuid_of(rig.guid));
        REQUIRE(runtime.scripts_of(entity).size() == 2);
        runtime.remove_script(entity, runtime.scripts_of(entity).front());
        REQUIRE(runtime.scripts_of(entity).size() == 1);
        rig.mouse(at, false);
        kit_test::key(ImGuiMod_Shift, false);
        rig.refresh();
        CHECK(rig.items() == core::json::array({2, 5, 8}));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - an item action in Play preserves the whole list pin through Stop") {
        script_list_rig rig = {};
        rig.numbers();
        auto &editor = rig.editor;
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        editor.pump(2);
        rig.refresh();
        capture_clipboard();
        gClipboard = "17";
        constexpr std::string_view LIST = "/scripts/0/fields/Items";
        (void) editor.ok("play.persist", core::json::object({
          {"entity", rig.guid}, {"path", std::format("{}.scripts[0].fields.Items", SCRIPT)},
        }));
        rig.refresh();
        rig.shift_item(0, ImGuiMouseButton_Left);
        REQUIRE(rig.items() == core::json::array({17, 5, 8}));
        gClipboard = "34";
        rig.item_action(2, PASTE_VALUE_ITEM);
        rig.item_action(0, RESET_VALUE_ITEM);
        CHECK(rig.items() == core::json::array({2, 5, 34}));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == LIST);
        CHECK(editor.context().undo().cursor() == depth);
        (void) editor.ok("play.stop");
        CHECK(rig.items() == core::json::array({2, 5, 34}));
        CHECK(editor.context().undo().cursor() == depth + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(own_fields(editor, rig.guid).root().contains("Items"));
    }

    TEST_CASE("inspector_panel - script list actions still copy paste and reset the entire field") {
        script_list_rig rig = {};
        rig.numbers();
        capture_clipboard();
        constexpr std::string_view PATH = "/scripts/0/fields/Items";
        constexpr auto GROUP = kit::widget_kind::PROPERTY_GROUP;
        activate(rig.editor, rig.panel, rig.scope, rig.control(0, "remove_item").id);
        const auto at = label_at(SCRIPT_SECTION, GROUP, PATH);
        shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Right);
        CHECK(clipboard_json() == core::json::array({5, 8}));
        gClipboard = "[4,3,2,1]";
        shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Left);
        CHECK(rig.items() == core::json::array({4, 3, 2, 1}));
        open_field_menu(rig.editor, rig.panel, rig.scope, SCRIPT_SECTION, GROUP, PATH);
        click_menu_item(rig.editor, rig.panel, rig.scope, RESET_VALUE_ITEM);
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        CHECK(script_row_names(SCRIPT_SECTION).size() == 3);
    }

    TEST_CASE("inspector_panel - Add edits the running list and Stop discards an unpinned addition") {
        script_list_rig rig = {};
        rig.numbers();
        const auto before = rig.editor.context().undo().size();
        (void) rig.editor.ok("play.start");
        rig.editor.pump(2);
        rig.refresh();
        rig.refresh();
        rig.add();
        CHECK(rig.items() == core::json::array({2, 5, 8, 0}));
        CHECK(rig.editor.context().undo().size() == before);
        (void) rig.editor.ok("play.stop");
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        CHECK(rig.editor.context().undo().size() == before);
    }

    TEST_CASE("inspector_panel - missing and undeclared script lists cannot invent an element type") {
        script_list_rig rig = {};
        SUBCASE("known class without the field") {
            load_script_classes(rig.editor, {declared_class("Game.Squad", {})});
        }
        SUBCASE("missing class") {
            load_script_classes(rig.editor, {});
        }
        rig.guid = rig.editor.create_entity("Scout");
        (void) rig.editor.ok("script.attach", core::json::object({
          {"entity", rig.guid}, {"className", "Game.Squad"},
          {"fields", core::json::object({{"Items", core::json::array({1, 2, 3, 4, 5})}})},
        }));
        select(rig.editor, rig.guid);
        rig.refresh();
        rig.refresh();
        REQUIRE(in_section(SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, "/scripts/0/fields/Items") != nullptr);
        CHECK(record().find("add_item") == nullptr);
        CHECK(record().find("remove_item") == nullptr);
        CHECK(record().find("move_item") == nullptr);
        CHECK(rig.items() == core::json::array({1, 2, 3, 4, 5}));
    }

    TEST_CASE("inspector_panel - a wrong asset in a paste leaves both script lists intact") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        const auto folder = rig.editor.project_directory() / "assets";
        (void) editor_test::write_silent_wav(folder / "steps.wav", 0.1);
        (void) editor_test::write_tiny_png(folder / "cell.png");
        const auto sound = rig.editor.ok("asset.import", core::json::object({{"source", "steps.wav"}}));
        const auto image = rig.editor.ok("asset.import", core::json::object({{"source", "cell.png"}}));
        const auto clip = sound.root()["uuid"].as_string();
        const auto texture = image.root()["uuid"].as_string();
        const auto initial = core::json::array({clip, ""}).to_string();
        rig.start(declared_class("Game.Squad", {
          {"Items", kind::LIST, initial, false, kind::ASSET, "conjure.audio.clip"},
        }));
        const auto other = rig.pair_with_squad();
        capture_clipboard();
        const auto depth = rig.editor.context().undo().cursor();
        const testing::log_capture logs;
        gClipboard = core::json::document::from_value(image.root()["uuid"]).to_string();
        rig.shift_item(0, ImGuiMouseButton_Left);
        CHECK(logs.contains(core::log_level::WARN, "different kind of asset"));
        gClipboard = core::json::array({clip, texture}).to_string();
        const auto at = label_at(SCRIPT_SECTION, kit::widget_kind::PROPERTY_GROUP, "/scripts/0/fields/Items");
        shift_click(rig.editor, rig.panel, rig.scope, at, ImGuiMouseButton_Left);
        for (const auto &target : {other, rig.guid}) {
            CHECK_FALSE(own_fields(rig.editor, target).root().contains("Items"));
        }
        CHECK(rig.editor.context().undo().cursor() == depth);
        gClipboard = core::json::document::from_value(sound.root()["uuid"]).to_string();
        rig.item_action(1, PASTE_VALUE_ITEM);
        for (const auto &target : {other, rig.guid}) {
            CHECK(own_fields(rig.editor, target).root()["Items"] == core::json::array({clip, clip}).root());
        }
        CHECK(rig.editor.context().undo().cursor() == depth + 1);
        gClipboard = core::json::document::from_value(image.root()["uuid"]).to_string();
        rig.item_menu(0);
        CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
    }

    TEST_CASE("inspector_panel - asset drops append on Add and replace on a row while clear keeps the slot") {
        using kind = scripting::script_field_kind;
        script_list_rig rig = {};
        const auto folder = rig.editor.project_directory() / "assets";
        (void) editor_test::write_silent_wav(folder / "steps.wav", 0.1);
        (void) editor_test::write_tiny_png(folder / "cell.png");
        const auto import = [&](std::string_view source) {
            const auto done = rig.editor.ok("asset.import", core::json::object({{"source", source}}));
            return std::string(done.root()["uuid"].as_string());
        };
        const auto sound = import("steps.wav");
        const auto image = import("cell.png");
        rig.start(declared_class("Game.Squad", {
          {"Items", kind::LIST, "[]", false, kind::ASSET, "conjure.audio.clip"},
        }));
        const auto drop = [&](std::string_view asset, math::vec2 target) {
            const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
            editor_ui_test::drop_asset(rig.editor, rig.panel, rig.scope, asset, target, size);
            rig.refresh();
            rig.refresh();
        };
        const auto add = []() {
            return CONJURE_REQUIRE_NOT_NULL(record().find("add_item")).bounds.centre();
        };
        const auto before = rig.editor.context().undo().size();
        drop(image, add());
        CHECK_FALSE(own_fields(rig.editor, rig.guid).root().contains("Items"));
        drop(sound, add());
        CHECK(rig.items() == core::json::array({sound}));
        CHECK(rig.editor.context().undo().size() == before + 1);
        activate(rig.editor, rig.panel, rig.scope, rig.control(0, "slot_clear").id);
        CHECK(rig.items() == core::json::array({""}));
        drop(sound, script_control("Items/0", kit::widget_kind::ASSET_SLOT).bounds.centre());
        CHECK(rig.items() == core::json::array({sound}));
        activate(rig.editor, rig.panel, rig.scope, rig.control(0, "remove_item").id);
        CHECK(rig.items() == core::json::document::array());
        CHECK(rig.editor.context().undo().size() == before + 4);
    }

    TEST_CASE("inspector_panel - script choices use signed values and toggling a mask preserves unnamed bits") {
        using kind = scripting::script_field_kind;
        using widget = kit::widget_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Mode", {
          {"mode", kind::ENUM, "12"},
          {"checks", kind::LIST, "[33]", false, kind::ENUM},
          {"broken", kind::ENUM, "42"},
        });
        type.fields[0].meta = core::json::object({
          {"enumNames", core::json::array({"Run", "Walk"})}, {"enumValues", core::json::array({12, -7})},
        });
        type.fields[1].meta = core::json::object({
          {"enumNames", core::json::array({"None", "Left", "Right"})},
          {"enumValues", core::json::array({0, 1, 8})}, {"enumFlags", true},
        });
        type.fields[2].meta = core::json::object({{"enumNames", core::json::array({"Bad"})}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Walker");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Mode"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(text_of(script_control("mode", widget::DROPDOWN)).find("Run") != std::string_view::npos);
        const auto *broken = row_in(SCRIPT_SECTION, "/scripts/0/fields/broken");
        REQUIRE(broken != nullptr);
        CHECK(inside(widget::DROPDOWN, broken->bounds) == nullptr);
        CHECK(inside(widget::NUMBER_FIELD, broken->bounds) == nullptr);
        const usize before = editor.context().undo().size();
        activate(editor, panel, scope, script_control("mode", widget::DROPDOWN).id);
        activate(editor, panel, scope, choice_id("Walk"));
        CHECK(own_fields(editor, guid).root()["mode"].as_i64() == -7);
        activate(editor, panel, scope, script_control("checks/0", widget::CHECKBOX, 1).id);
        CHECK(own_fields(editor, guid).root()["checks"][0].as_i64() == 41);
        activate(editor, panel, scope, script_control("checks/0", widget::CHECKBOX).id);
        CHECK(own_fields(editor, guid).root()["checks"][0].as_i64() == 40);
        CHECK(editor.context().undo().size() == before + 3);
        (void) editor.ok("history.undo");
        CHECK(own_fields(editor, guid).root()["checks"][0].as_i64() == 41);
        (void) editor.ok("history.undo");
        CHECK_FALSE(own_fields(editor, guid).root().contains("checks"));
        CHECK(own_fields(editor, guid).root()["mode"].as_i64() == -7);
    }

    TEST_CASE("regression - #421 default Entity takes an object but no number and unknown defaults take no edit") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Follower", {
          {"broken", kind::INT32, ""},
          {"speed", kind::INT32, "5"},
          {"target", kind::ENTITY, "0"},
        })});
        const std::string guid = editor.create_entity("Following");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Follower"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"broken", "speed", "target"});
        const auto &target = script_control("target", kit::widget_kind::DROPDOWN);
        CHECK(target.fill == kit::colour_token::SUNKEN);
        CHECK(text_of(target).find("None") != std::string_view::npos);
        CHECK(number_in(SCRIPT_SECTION, "/scripts/0/fields/speed", 0).fill == kit::colour_token::SUNKEN);
        type_into(editor, panel, scope, target.id, "42");
        CHECK(own_fields(editor, guid).root().size() == 0);
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw(editor, panel, scope);
        const kit::record_item *broken = row_in(SCRIPT_SECTION, "/scripts/0/fields/broken");
        REQUIRE(broken != nullptr);
        CHECK(inside(kit::widget_kind::NUMBER_FIELD, broken->bounds) == nullptr);
        activate(editor, panel, scope, script_control("target", kit::widget_kind::DROPDOWN).id);
        activate(editor, panel, scope, choice_id("Following"));
        CHECK(own_fields(editor, guid).root()["target"].as_u64() == editor.scene().find_guid(uuid_of(guid)).to_u64());
        // An Entity the entity holds itself is also editable.
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid},
          {"path", "script.scripts[0].fields"},
          {"value", core::json::object({{"target", 0}})},
        }));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_control("target", kit::widget_kind::DROPDOWN).fill == kit::colour_token::SUNKEN);
        activate(editor, panel, scope, script_control("target", kit::widget_kind::DROPDOWN).id);
        activate(editor, panel, scope, choice_id("Following"));
        const auto &held = script_control("target", kit::widget_kind::DROPDOWN);
        CHECK(text_of(held).find("Following") != std::string_view::npos);
    }

    TEST_CASE("inspector_panel - one click opens the object list while finishing a number edit") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Track", {
          {"Speed", kind::INT32, "1"}, {"Target", kind::ENTITY, "0"},
        })});
        const auto holder = editor.create_entity("Tracker");
        (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.Track"}}));
        select(editor, holder);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto frame = [&] { draw(editor, panel, scope); };
        frame();
        frame();
        ImGui::ActivateItemByID(number_in(SCRIPT_SECTION, "/scripts/0/fields/Speed", 0).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frame();
        frame();
        kit_test::type_text("27");
        frame();
        const auto &button = script_control("Target", kit::widget_kind::DROPDOWN);
        const auto point = button.bounds.centre();
        const u32 id = button.id;
        const auto before = editor.context().revision();
        scope.set_mouse(point, false);
        frame();
        scope.set_mouse(point, true);
        frame();
        frame();
        REQUIRE(own_fields(editor, holder).root()["Speed"].as_i64() == 27);
        CHECK(editor.context().revision() != before);
        CHECK(script_control("Target", kit::widget_kind::DROPDOWN).id == id);
        scope.set_mouse(point, false);
        frame();
        frame();
        CHECK(choice_id("Tracker") != 0);
        CHECK(choice_id("None") != 0);
    }

    TEST_CASE("inspector_panel - duplicate object choices are numbered under their parent and at the root") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Link", {{"Target", kind::ENTITY, "0"}})});
        const auto holder = editor.create_entity("Car");
        (void) editor.create_entity("Wheel", holder);
        const auto second = editor.create_entity("Wheel", holder);
        (void) editor.create_entity("Wheel");
        const auto last = editor.create_entity("Wheel");
        (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.Link"}}));
        select(editor, holder);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, script_control("Target", kit::widget_kind::DROPDOWN).id);
        std::vector<u32> choices = {};
        std::vector<std::string> labels = {};
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW && text_of(item).find("Wheel") != std::string_view::npos) {
                choices.push_back(item.id);
                labels.emplace_back(text_of(item));
            }
        }
        REQUIRE(choices.size() == 4);
        CHECK(labels[0].find("Car (1)") != std::string::npos);
        CHECK(labels[1].find("Car (2)") != std::string::npos);
        CHECK(labels[2].find("(1)") != std::string::npos);
        CHECK(labels[2].find("Car") == std::string::npos);
        CHECK(labels[3].find("(2)") != std::string::npos);
        SUBCASE("siblings") {
            activate(editor, panel, scope, choices[1]);
            const auto wheel = editor.scene().find_guid(uuid_of(second));
            CHECK(own_fields(editor, holder).root()["Target"].as_u64() == wheel.to_u64());
        }
        SUBCASE("roots") {
            activate(editor, panel, scope, choices[3]);
            const auto root = editor.scene().find_guid(uuid_of(last));
            CHECK(own_fields(editor, holder).root()["Target"].as_u64() == root.to_u64());
        }
    }

    TEST_CASE("inspector_panel - a chosen object follows a rename and Undo restores the missing target by identity") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Link", {{"Target", kind::ENTITY, "0"}})});
        const auto holder = editor.create_entity("Owner");
        const auto target = editor.create_entity("Door");
        (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.Link"}}));
        select(editor, holder);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto show = [&]() {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            return std::string(text_of(script_control("Target", kit::widget_kind::DROPDOWN)));
        };
        const auto choose = [&](std::string_view name) {
            activate(editor, panel, scope, script_control("Target", kit::widget_kind::DROPDOWN).id);
            activate(editor, panel, scope, choice_id(name));
        };
        REQUIRE(show().find("None") != std::string::npos);
        const usize before = editor.context().undo().size();
        choose("Door");
        CHECK(show().find("Door") != std::string::npos);
        CHECK(editor.context().undo().size() == before + 1);
        SUBCASE("Copy Value and Paste follow the same typed field rules") {
            capture_clipboard();
            constexpr auto ROW = kit::widget_kind::PROPERTY_ROW;
            constexpr std::string_view TARGET = "/scripts/0/fields/Target";
            const auto point = label_at(SCRIPT_SECTION, ROW, TARGET);
            shift_click(editor, panel, scope, point, ImGuiMouseButton_Right);
            REQUIRE_FALSE(gClipboard.empty());
            choose("None");
            shift_click(editor, panel, scope, point, ImGuiMouseButton_Left);
            CHECK(show().find("Door") != std::string::npos);
            choose("None");
            (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
            shift_click(editor, panel, scope, point, ImGuiMouseButton_Left);
            CHECK(show().find("None") != std::string::npos);
            CHECK(own_fields(editor, holder).root()["Target"].as_u64(1) == 0);
        }
        SUBCASE("without a class the serialized mark still identifies the field") {
            const auto saved = editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto script = core::json::document::from_value(saved.root()["value"]);
            REQUIRE(script.root()["scripts"][0]["entityFields"][0].as_string() == "Target");
            load_script_classes(editor, {});
            (void) editor.ok("component.set", core::json::object({
              {"entity", holder}, {"path", "script"}, {"value", script},
            }));
            CHECK(show().find("Door") != std::string::npos);
            CHECK(script_control("Target", kit::widget_kind::DROPDOWN).fill == kit::colour_token::CLEAR);
        }
        SUBCASE("a scene edit cancels an open list before it can clear the field") {
            activate(editor, panel, scope, script_control("Target", kit::widget_kind::DROPDOWN).id);
            const u32 stale = choice_id("None");
            (void) editor.ok("entity.rename", core::json::object({{"entity", target}, {"name", "Gate"}}));
            activate(editor, panel, scope, stale);
            CHECK(show().find("Gate") != std::string::npos);
            CHECK(editor.context().undo().size() == before + 2);
        }
        SUBCASE("rename and clear") {
            (void) editor.ok("entity.rename", core::json::object({{"entity", target}, {"name", "Gate"}}));
            CHECK(show().find("Gate") != std::string::npos);
            choose("None");
            CHECK(own_fields(editor, holder).root()["Target"].as_u64(1) == 0);
        }
        SUBCASE("delete, undo twice, and redo") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
            CHECK(show().find("Missing Object") != std::string::npos);
            (void) editor.ok("history.undo");
            CHECK(show().find("Door") != std::string::npos);
            (void) editor.ok("history.undo");
            CHECK(show().find("None") != std::string::npos);
            (void) editor.ok("history.redo");
            const u64 live = editor.scene().find_guid(uuid_of(target)).to_u64();
            CHECK(own_fields(editor, holder).root()["Target"].as_u64() == live);
        }
        SUBCASE("a Play edit ends with Stop") {
            (void) editor.ok("play.start");
            editor.pump(1);
            CHECK(show().find("Door") != std::string::npos);
            choose("None");
            CHECK(show().find("None") != std::string::npos);
            (void) editor.ok("play.stop");
            CHECK(show().find("Door") != std::string::npos);
        }
    }

    TEST_CASE("inspector_panel - choosing a list element by its parent survives a prefab child restore") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const auto type = declared_class("Game.Car", {{"Wheels", kind::LIST, "[0,0]", false, kind::ENTITY}});
        load_script_classes(editor, {type});
        const auto car = editor.create_entity("Car");
        const auto front = editor.create_entity("Front", car);
        const auto rear = editor.create_entity("Rear", car);
        (void) editor.create_entity("Wheel", front);
        const auto wheel = editor.create_entity("Wheel", rear);
        (void) editor.ok("script.attach", core::json::object({{"entity", car}, {"className", "Game.Car"}}));
        select(editor, car);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, script_control("Wheels/1", kit::widget_kind::DROPDOWN).id);
        kit_test::type_text("rear");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        usize matches = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW && text_of(item).find("Wheel") != std::string_view::npos) {
                ++matches;
            }
        }
        REQUIRE(matches == 1);
        activate(editor, panel, scope, choice_id("Wheel"));
        const auto check = [&] {
            const auto own = own_fields(editor, car);
            const auto list = own.root()["Wheels"];
            REQUIRE(list.size() == 2);
            CHECK(list[0].as_u64(1) == 0);
            const auto live = editor.scene().find_guid(uuid_of(wheel));
            REQUIRE_FALSE(live.is_null());
            CHECK(list[1].as_u64() == live.to_u64());
        };
        check();
        (void) editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", wheel}}));
        (void) editor.ok("history.undo");
        check();
        const auto changes = scene::prefab::diff(editor.scene(), editor.scene().find_guid(uuid_of(car)));
        CONJURE_REQUIRE_OK(changes);
        CHECK(changes->entries.empty());
    }

    TEST_CASE("regression - #421 an edit of one script leaves what the entity's other script holds") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {
          declared_class("Game.First", {{"speed", kind::INT32, "5"}, {"steps", kind::INT32, "3"}}),
          declared_class("Game.Second", {{"count", kind::INT32, "7"}, {"size", kind::INT32, "9"}}),
        });
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.First"},
          {"fields", core::json::object({{"speed", 6}})},
        }));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Second"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND = "conjure.scripting.script_component[1]";
        type_into(editor, panel, scope, number_in(SECOND, "/scripts/1/fields/count", 0).id, "8");
        CHECK(own_fields(editor, guid, 0) == core::json::object({{"speed", 6}}));
        CHECK(own_fields(editor, guid, 1) == core::json::object({{"count", 8}}));
    }

    TEST_CASE("inspector_panel - #487 clear one object or typed asset in a script list without merging edits") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "steps.wav", 0.1);
        const auto added = editor.ok("asset.import", core::json::object({{"source", "steps.wav"}}));
        const auto sound = std::string(added.root()["uuid"].as_string());
        load_script_classes(editor, {declared_class("Game.Door", {
          {"Target", kind::ENTITY, "0"},
          {"sounds", kind::LIST, "[\"\", \"\"]", false, kind::ASSET, "conjure.audio.clip"},
        })});
        const auto holder = editor.create_entity("Owner");
        (void) editor.create_entity("Door");
        (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.Door"}}));
        select(editor, holder);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto button = [&](std::string_view field, std::string_view key) {
            const auto path = std::format("/scripts/0/fields/{}", field);
            const auto bounds = CONJURE_REQUIRE_NOT_NULL(row_in(SCRIPT_SECTION, path)).bounds;
            for (const auto &item : record().items()) {
                if (record().key_of(item) == key && bounds.contains(item.bounds.centre())) {
                    return item.id;
                }
            }
            return u32{0};
        };
        const usize steps = editor.context().undo().size();
        SUBCASE("object") {
            activate(editor, panel, scope, script_control("Target", kit::widget_kind::DROPDOWN).id);
            activate(editor, panel, scope, choice_id("Door"));
            const auto clear = button("Target", "slot_clear");
            REQUIRE(clear != 0);
            activate(editor, panel, scope, clear);
            CHECK(own_fields(editor, holder).root()["Target"].as_u64(1) == 0);
            CHECK(editor.context().undo().size() == steps + 2);
            (void) editor.ok("history.undo");
            CHECK(own_fields(editor, holder).root()["Target"].as_u64() != 0);
        }
        SUBCASE("one asset") {
            activate(editor, panel, scope, button("sounds/1", "slot_list"));
            activate(editor, panel, scope, choice_id("steps"));
            CHECK(own_fields(editor, holder).root()["sounds"][1].as_string() == sound);
            CHECK(button("sounds/0", "slot_clear") == 0);
            activate(editor, panel, scope, button("sounds/1", "slot_clear"));
            CHECK(own_fields(editor, holder).root()["sounds"][1].as_string().empty());
            CHECK(editor.context().undo().size() == steps + 2);
            (void) editor.ok("history.undo");
            CHECK(own_fields(editor, holder).root()["sounds"][1].as_string() == sound);
        }
    }


    TEST_CASE("inspector_panel - #417 a script's asset fields and lists are slots that take a dropped asset") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets";
        (void) editor_test::write_silent_wav(folder / "steps.wav", 0.1);
        (void) editor_test::write_tiny_png(folder / "cell.png");
        const auto import = [&](std::string_view source) {
            const core::json::document done = editor.ok("asset.import", core::json::object({{"source", source}}));
            return std::string(done.root()["uuid"].as_string());
        };
        const std::string sound = import("steps.wav");
        const std::string picture = import("cell.png");
        load_script_classes(editor, {declared_class("Game.Door", {
          {"openSound", kind::ASSET, "\"\"", false, kind::INT32, "conjure.audio.clip"},
          {"signs", kind::LIST, "[\"\", \"\"]", false, kind::ASSET, "conjure.renderer.texture"},
          {"title", kind::STRING, "\"\""},
        })});
        const std::string guid = editor.create_entity("Door");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Door"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        const auto slot_of = [&](std::string_view field) {
            const kit::record_item *row = row_in(SCRIPT_SECTION, std::format("/scripts/0/fields/{}", field));
            REQUIRE(row != nullptr);
            return inside(kit::widget_kind::ASSET_SLOT, row->bounds);
        };
        const auto drop = [&](std::string_view field, std::string_view asset) {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *slot = slot_of(field);
            REQUIRE(slot != nullptr);
            const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
            editor_ui_test::drop_asset(editor, panel, scope, asset, slot->bounds.centre(), size);
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // A string is still a text field.
        CHECK(slot_of("title") == nullptr);
        drop("openSound", picture);
        CHECK(own_fields(editor, guid).root().size() == 0);
        drop("openSound", sound);
        REQUIRE(own_fields(editor, guid).root().size() == 1);
        CHECK(own_fields(editor, guid).root()["openSound"].as_string() == sound);
        drop("signs/1", sound);
        CHECK(own_fields(editor, guid).root().size() == 1);
        drop("signs/1", picture);
        REQUIRE(own_fields(editor, guid).root()["signs"].size() == 2);
        CHECK(own_fields(editor, guid).root()["signs"][0].as_string().empty());
        CHECK(own_fields(editor, guid).root()["signs"][1].as_string() == picture);
        (void) editor.ok("history.undo");
        CHECK_FALSE(own_fields(editor, guid).root().contains("signs"));
        CHECK(own_fields(editor, guid).root()["openSound"].as_string() == sound);
    }

    TEST_CASE("regression - #421 a script that does not run in play lists its own values, each with a pin that works") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Still");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid},
          {"className", "Game.Mover"},
          {"fields", core::json::object({{"speed", 6}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        // Play starts without the class, so the script gets no instance; its class is known only after that.
        (void) editor.ok("play.start");
        editor.pump(2);
        load_script_classes(editor, {declared_class("Game.Mover", {
          {"speed", kind::INT32, "5"},
          {"steps", kind::INT32, "3"},
        })});
        // Play added no field to the one the entity holds.
        REQUIRE(own_fields(editor, guid).root().size() == 1);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed"});
        CHECK(label_shown("Not running."));
        CHECK(label_shown("Only its own values are listed."));
        alt_click_row(editor, panel, scope, SCRIPT_SECTION, "/scripts/0/fields/speed");
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == "/scripts/0/fields/speed");
        (void) editor.ok("play.stop");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(script_row_names(SCRIPT_SECTION) == std::vector<std::string>{"speed", "steps"});
        CHECK_FALSE(label_shown("Not running."));
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - Remove in Play destroys only the chosen script on each object") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Twin", {}), declared_class("Game.Other", {})});
        const auto [a, b] = create_pair(editor);
        bool multi = true;
        usize turn = 0;
        SUBCASE("one object") {
            multi = false;
        }
        SUBCASE("both objects") {}
        SUBCASE("second occurrence on both") {
            turn = 1;
        }
        for (const auto &guid : {a, b}) {
            for (int i = 0; i < 2; ++i) {
                (void) editor.ok("script.attach", core::json::object({
                  {"entity", guid}, {"className", i == 0 ? "Game.Twin" : "Game.Other"},
                }));
            }
        }
        (void) editor.ok("play.start");
        editor.pump(2);
        if (multi) {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({a, b})}}));
        } else {
            select(editor, a);
        }
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto slot = [&](const std::string &guid, usize index) {
            const auto scripts = runtime.scripts_of(editor.scene().find_guid(uuid_of(guid)));
            REQUIRE(index < scripts.size());
            return CONJURE_REQUIRE_NOT_NULL(runtime.entry(scripts[index])).managedSlot;
        };
        const auto chosen = slot(a, turn);
        const auto kept = slot(a, 1 - turn);
        const auto otherChosen = slot(b, turn);
        const auto otherKept = slot(b, 1 - turn);
        REQUIRE(chosen != kept);
        REQUIRE(otherChosen != otherKept);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *section = section_of(turn == 0 ? SCRIPT_SECTION : "conjure.scripting.script_component[1]");
        REQUIRE(section != nullptr);
        right_click(editor, panel, scope, centre_of(*section));
        std::vector<i32> destroyed = {};
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.set_destroy_hook([&](i32 id) { destroyed.push_back(id); });
        click_menu_item(editor, panel, scope, inspector_panel::REMOVE_ITEM);
        host.set_destroy_hook({});
        CHECK(slot(a, 0) == kept);
        CHECK(slot(b, 0) == (multi ? otherKept : otherChosen));
        if (multi) {
            CHECK(destroyed == std::vector<i32>{chosen, otherChosen});
        } else {
            CHECK(destroyed == std::vector<i32>{chosen});
        }
        // The last script on each object also gets its callback during the edit.
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        destroyed.clear();
        host.set_destroy_hook([&](i32 id) { destroyed.push_back(id); });
        click_menu_item(editor, panel, scope, inspector_panel::REMOVE_ITEM);
        host.set_destroy_hook({});
        CHECK_FALSE(has_component(editor, a, SCRIPT));
        if (multi) {
            CHECK_FALSE(has_component(editor, b, SCRIPT));
            CHECK(destroyed == std::vector<i32>{kept, otherKept});
        } else {
            CHECK(has_component(editor, b, SCRIPT));
            CHECK(destroyed == std::vector<i32>{kept});
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - Remove rolls back when a neighbour loses the chosen Mover but keeps another script") {
        editor_test::headless_editor editor = {};
        load_script_classes(editor, {declared_class("Game.Mover", {}), declared_class("Game.Runner", {})});
        const auto [a, b] = create_pair(editor);
        for (const auto &guid : {a, b}) {
            for (int copy = 0; copy < 2; ++copy) {
                (void) editor.ok("script.attach", core::json::object({
                  {"entity", guid}, {"className", copy == 0 ? "Game.Mover" : "Game.Runner"},
                }));
            }
        }
        const auto before = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({a, b})}}));
        (void) editor.ok("play.persist", core::json::object({
          {"entity", a}, {"path", "script.scripts[0].fields"},
        }));
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto first = editor.scene().find_guid(uuid_of(a));
        const auto second = editor.scene().find_guid(uuid_of(b));
        const auto from = runtime.scripts_of(first);
        const auto to = runtime.scripts_of(second);
        REQUIRE(from.size() == 2);
        REQUIRE(to.size() == 2);
        const auto removing = CONJURE_REQUIRE_NOT_NULL(runtime.entry(from.front())).managedSlot;
        const auto survivor = CONJURE_REQUIRE_NOT_NULL(runtime.entry(to.back())).managedSlot;
        inspector_selection selection = {};
        u64 generation = 0;
        REQUIRE(selection.prepare(editor.context(), generation));
        REQUIRE(selection.scripts().size() == 2);
        bool called = false;
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.set_destroy_hook([&](i32 slot) {
            if (slot == removing) {
                called = true;
                runtime.remove_script(second, to.front());
            }
        });
        selection.remove_script(editor.context(), selection.scripts().front());
        host.set_destroy_hook({});
        REQUIRE(called);
        const auto restored = runtime.scripts_of(first);
        REQUIRE(restored.size() == 2);
        CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(restored.front())).playIndex == 0);
        CHECK(editor.ok("play.persisted").root()["entries"].size() == 1);
        const auto left = runtime.scripts_of(second);
        REQUIRE(left.size() == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left.front())).managedSlot == survivor);
        CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left.front())).playIndex == 1);
        CHECK(editor.log().contains(core::log_level::WARN, "The script has gone away."));
        CHECK(editor.context().undo().cursor() == before);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - each Play removal sees what the preceding OnDestroy left") {
        editor_test::headless_editor editor = {};
        using kind = scripting::script_field_kind;
        load_script_classes(editor, {
          declared_class("Game.Runner", {}), declared_class("Game.Mover", {}), declared_class("Game.Points", {
          {"Score", kind::INT32, "0"},
        })});
        const auto [a, b] = create_pair(editor);
        for (const auto &guid : {a, b}) {
            for (const auto *name : {"Game.Mover", "Game.Points"}) {
                (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", name}}));
            }
        }
        // Another script must also keep its own instance if the group rolls back.
        (void) editor.ok("script.attach", core::json::object({{"entity", a}, {"className", "Game.Runner"}}));
        const auto before = editor.context().undo().cursor();
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({a, b})}}));
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto first = editor.scene().find_guid(uuid_of(a));
        const auto second = editor.scene().find_guid(uuid_of(b));
        const auto from = runtime.scripts_of(first);
        const auto to = runtime.scripts_of(second);
        REQUIRE(from.size() == 3);
        REQUIRE(to.size() == 2);
        const auto removing = CONJURE_REQUIRE_NOT_NULL(runtime.entry(from[0])).managedSlot;
        const auto runner = CONJURE_REQUIRE_NOT_NULL(runtime.entry(from[2])).managedSlot;
        REQUIRE(runner != removing);
        bool lost = false;
        SUBCASE("the other object gained points") {}
        SUBCASE("the other object lost the target so the first step rolls back") {
            lost = true;
            (void) editor.ok("play.persist", core::json::object({
              {"entity", a}, {"path", "script.scripts[0].fields"},
            }));
        }
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(editor.context(), scope));
        REQUIRE(selection.scripts().size() == 2);
        bool called = false;
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.set_destroy_hook([&](i32 slot) {
            if (slot == removing) {
                called = true;
                const auto points = core::json::init_value(10).to_document();
                CONJURE_REQUIRE_OK(runtime.set_field(to[1], scripting::script_name_hash("Score"), points.root()));
                if (lost) {
                    runtime.remove_script(second, to[0]);
                }
            }
        });
        selection.remove_script(editor.context(), selection.scripts().front());
        host.set_destroy_hook({});
        CHECK(called);
        CHECK(editor.context().undo().cursor() == before);
        const auto left = runtime.scripts_of(first);
        REQUIRE(left.size() == (lost ? 3u : 2u));
        CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left.back())).managedSlot == runner);
        CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left.back())).playIndex == 2);
        if (lost) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left[0])).playIndex == 0);
            CHECK(CONJURE_REQUIRE_NOT_NULL(runtime.entry(left[1])).playIndex == 1);
            const auto pins = editor.ok("play.persisted");
            REQUIRE(pins.root()["entries"].size() == 1);
            CHECK(pins.root()["entries"][0]["path"].as_string().ends_with("scripts[0].fields"));
            (void) editor.ok("play.unpersist", core::json::object({{"all", true}}));
        }
        const auto saved = runtime.scripts_of(second);
        REQUIRE(saved.size() == 1);
        const auto fields = runtime.collect_entry_fields(saved.front());
        CONJURE_REQUIRE_OK(fields);
        CHECK(fields.value().root()["Score"].as_i64() == 10);
        (void) editor.ok("play.stop");
        CHECK(editor.context().undo().cursor() == before);
    }

    TEST_CASE("inspector_panel - a script's Remove removes that script alone, and the component with the last") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.First", {"speed"});
        register_script_class(editor, "Game.Second", {"count"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.First"}}));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Second"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of("conjure.scripting.script_component[1]") != nullptr);
        CHECK(text_of(*section_of("conjure.scripting.script_component[1]")) == "Second");
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        click_menu_item(editor, panel, scope, inspector_panel::REMOVE_ITEM);
        const core::json::document left =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        REQUIRE(left.root()["value"]["scripts"].size() == 1);
        CHECK(left.root()["value"]["scripts"][0]["class"].as_string() == "Game.Second");
        draw(editor, panel, scope);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(section_of("conjure.scripting.script_component[1]") == nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        click_menu_item(editor, panel, scope, inspector_panel::REMOVE_ITEM);
        CHECK_FALSE(has_component(editor, guid, SCRIPT));
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - two quick script switch clicks neither fold nor open a script") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Scripted");
        const std::string source = "using Conjure; namespace Game; class Slide : ScriptBehaviour { }";
        (void) editor.ok("script.write", editor_test::script_write_args("Slide.cs", source));
        register_script_class(editor, "Game.Slide", {"speed"});
        for (const auto name : {"Game.Slide", "Game.Gone"}) {
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", name}}));
        }
        select(editor, guid);
        bool opened = false;
        editor.context().set_file_opener([&opened](const std::filesystem::path &, bool) {
            opened = true;
            return core::result<void>::success();
        });
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *missing = section_of("conjure.scripting.script_component[1]");
        REQUIRE(missing != nullptr);
        CHECK(inside(kit::widget_kind::CHECKBOX, missing->bounds) == nullptr);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        const auto *item = inside(kit::widget_kind::CHECKBOX, section_of(SCRIPT_SECTION)->bounds);
        REQUIRE(item != nullptr);
        const auto at = centre_of(*item);
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        draw(editor, panel, scope);
        const auto depth = editor.context().undo().cursor();
        for (const bool off : {true, false}) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            draw(editor, panel, scope);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            CHECK(script_row_names(SCRIPT_SECTION).size() == 1);
            const auto state = editor.ok("component.list", core::json::object({{"entity", guid}}));
            CHECK(state.root()["switchedOff"].size() == (off ? 1u : 0u));
            CHECK_FALSE(opened);
        }
        CHECK(editor.context().undo().cursor() == depth + 2);
    }

    TEST_CASE("inspector_panel - #422 a script opens by a double click on its name and from its menu") {
        editor_test::headless_editor editor = {};
        const std::string toys =
          "using Conjure; namespace Game; class Swing : ScriptBehaviour { } class Slide : ScriptBehaviour { }";
        (void) editor.ok("script.write", editor_test::script_write_args("Toys.cs", toys));
        register_script_class(editor, "Game.Slide", {"speed"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Slide"}}));
        // A class no build has loaded opens too: its file is found by the entry's hash. One no file declares does not.
        const std::string fresh = "using Conjure; namespace Game; class Fresh : ScriptBehaviour { }";
        (void) editor.ok("script.write", editor_test::script_write_args("New.cs", fresh));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Fresh"}}));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Gone"}}));
        select(editor, guid);
        std::vector<std::pair<std::string, bool>> opened = {};
        editor.context().set_file_opener([&opened](const std::filesystem::path &file, bool showInFolder) {
            opened.emplace_back(file.filename().string(), showInFolder);
            return core::result<void>::success();
        });
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto rows = [] {
            return script_row_names(SCRIPT_SECTION).size();
        };
        REQUIRE(rows() == 1);
        const auto click = [&](const math::vec2 &at) {
            ImGuiIO &io = ImGui::GetIO();
            io.AddMousePosEvent(at.x, at.y);
            draw(editor, panel, scope);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            draw(editor, panel, scope);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            draw(editor, panel, scope);
        };
        const math::vec2 title = centre_of(*section_of(SCRIPT_SECTION));
        click(title);
        CHECK(opened.empty());
        CHECK(rows() == 0);
        click(title);
        draw(editor, panel, scope);
        REQUIRE(opened.size() == 1);
        CHECK(opened[0] == std::pair<std::string, bool>("Toys.cs", false));
        CHECK(rows() == 1);
        // A component that is no script opens nothing.
        const math::vec2 transform = centre_of(*section_of(TRANSFORM));
        click(transform);
        click(transform);
        CHECK(opened.size() == 1);
        draw(editor, panel, scope);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        check_section_menu(true);
        click_menu_item(editor, panel, scope, inspector_panel::OPEN_SCRIPT_ITEM);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        click_menu_item(editor, panel, scope, inspector_panel::SHOW_IN_FOLDER_ITEM);
        REQUIRE(opened.size() == 3);
        CHECK_FALSE(opened[1].second);
        CHECK(opened[2] == std::pair<std::string, bool>("Toys.cs", true));
        right_click(editor, panel, scope, centre_of(*section_of("conjure.scripting.script_component[1]")));
        click_menu_item(editor, panel, scope, inspector_panel::OPEN_SCRIPT_ITEM);
        REQUIRE(opened.size() == 4);
        CHECK(opened[3] == std::pair<std::string, bool>("New.cs", false));
        right_click(editor, panel, scope, centre_of(*section_of("conjure.scripting.script_component[2]")));
        click_menu_item(editor, panel, scope, inspector_panel::OPEN_SCRIPT_ITEM);
        CHECK(opened.size() == 4);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - a script section's Copy as JSON copies that script alone, as a one-script component") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", {"speed"});
        register_script_class(editor, "Game.Tuned", {"count"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Mover"}}));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Tuned"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        capture_clipboard();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND = "conjure.scripting.script_component[1]";
        REQUIRE(section_of(SECOND) != nullptr);
        right_click(editor, panel, scope, centre_of(*section_of(SECOND)));
        click_menu_item(editor, panel, scope, inspector_panel::COPY_JSON_ITEM);
        const core::result<core::json::document> copied = core::json::document::parse(gClipboard);
        REQUIRE(copied.has_value());
        REQUIRE(copied.value().root()["scripts"].size() == 1);
        CHECK(copied.value().root()["scripts"][0]["class"].as_string() == "Game.Tuned");
        // Still a value of the component: set back on the entity, it leaves that one script.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "script"}, {"value", copied.value()}})
        );
        const core::json::document left =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        REQUIRE(left.root()["value"]["scripts"].size() == 1);
        CHECK(left.root()["value"]["scripts"][0]["class"].as_string() == "Game.Tuned");
        // The first script's section copies the first alone.
        draw(editor, panel, scope);
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Mover"}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        right_click(editor, panel, scope, centre_of(*section_of(SCRIPT_SECTION)));
        click_menu_item(editor, panel, scope, inspector_panel::COPY_JSON_ITEM);
        const core::result<core::json::document> first = core::json::document::parse(gClipboard);
        REQUIRE(first.has_value());
        REQUIRE(first.value().root()["scripts"].size() == 1);
        CHECK(first.value().root()["scripts"][0]["class"].as_string() == "Game.Tuned");
    }
#endif

    TEST_CASE("inspector_panel - the guid, parent and disabled components have no pins, in the Entity section") {
        // editor UX round 2, items 13 and 13a: the entity's own components move into the Entity section, shown in
        // Advanced; they still have no pins (they belong to the entity, which its own pin pins).
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string guid = editor.create_entity("Child", parent);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        panel.set_advanced(true);
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view GUID = "conjure.scene.guid";
        constexpr std::string_view PARENT = "conjure.scene.parent";
        constexpr std::string_view DISABLED = "conjure.scene.disabled";
        // No section of their own below the components.
        for (const std::string_view component : {GUID, PARENT, DISABLED, NAME}) {
            CAPTURE(component);
            CHECK(section_of(component) == nullptr);
        }
        // The guid's row and the parent link's group are drawn in the Entity section, without pins.
        const kit::record_item *guidRow = row_in(ENTITY_SECTION, inspector_panel::GUID_KEY);
        REQUIRE(guidRow != nullptr);
        CHECK(inside(kit::widget_kind::PIN_TOGGLE, guidRow->bounds) == nullptr);
        const kit::record_item *parentGroup = in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, PARENT);
        REQUIRE(parentGroup != nullptr);
        CHECK(inside(kit::widget_kind::PIN_TOGGLE, parentGroup->bounds) == nullptr);
        REQUIRE(row_in(ENTITY_SECTION, "/value") != nullptr);
        CHECK(row_pin(ENTITY_SECTION, "/value") == 0);
        CHECK(row_pin(ENTITY_SECTION, "/siblingIndex") == 0);
        // An Alt + left click on them pins nothing.
        alt_click_row(editor, panel, scope, ENTITY_SECTION, inspector_panel::GUID_KEY);
        alt_click_row(editor, panel, scope, ENTITY_SECTION, "/value");
        CHECK(pins(editor).empty());
        // The name is pinned through the Entity section's pin (a component pin of the name).
        REQUIRE(header_pin(ENTITY_SECTION) != 0);
        activate(editor, panel, scope, header_pin(ENTITY_SECTION));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::COMPONENT);
        CHECK(pins(editor)[0].component == NAME);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - regression - F087 the parent link and the prefab markers are read only in "
      "Advanced") {
        // component.set refuses the components the scene keeps (code sweep F087), so Advanced shows them read only:
        // their fields take the READ_ONLY look (a clear fill, muted text), and typing into one sends no command, so
        // nothing changes, no undo entry is added and no refused command is logged.
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string leaf = editor.create_entity("Leaf", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, leaf);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        panel.set_advanced(true);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, "conjure.scene.parent") != nullptr);
        REQUIRE(in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, "conjure.scene.prefab_link") != nullptr);
        const usize entries = editor.context().undo().entries().size();
        const std::string before = editor.serialised_scene();

        const kit::record_item &siblingIndex = number_in(ENTITY_SECTION, "/siblingIndex", 0);
        CHECK(siblingIndex.fill == kit::colour_token::CLEAR);
        CHECK(siblingIndex.text == kit::colour_token::MUTED);
        const u32 siblingIndexId = siblingIndex.id;
        const kit::record_item *assetRow = row_in(ENTITY_SECTION, "/assetGuid");
        REQUIRE(assetRow != nullptr);
        const kit::record_item *assetGuid = inside(kit::widget_kind::TEXT_FIELD, assetRow->bounds);
        REQUIRE(assetGuid != nullptr);
        CHECK(assetGuid->fill == kit::colour_token::CLEAR);
        CHECK(assetGuid->text == kit::colour_token::MUTED);
        const u32 assetGuidId = assetGuid->id;

        type_into(editor, panel, scope, siblingIndexId, "7");
        type_into(editor, panel, scope, assetGuidId, core::uuid::generate().to_string().c_str());

        CHECK(editor.context().undo().entries().size() == entries);
        CHECK(editor.serialised_scene() == before);
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "component.set failed"));
    }

    TEST_CASE("inspector_panel - regression - F087 Add component offers none of the components the scene keeps") {
        // entity.set_parent and the prefab commands change the parent link and the prefab markers; component.add
        // refuses the parent link, and a guid it adds can never be removed, so the menu never lists them.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        draw(editor, panel, scope);
        expand_component_groups(editor, panel, scope);
        REQUIRE(menu_item(SPRITE) != nullptr);
        const std::array<std::string_view, 5> keptByScene = {
          "conjure.scene.parent",
          "conjure.scene.children",
          "conjure.scene.prefab_instance",
          "conjure.scene.prefab_link",
          "conjure.scene.guid",
        };
        for (const std::string_view kept : keptByScene) {
            CAPTURE(kept);
            CHECK(menu_item(kept) == nullptr);
        }
        kit::close_current_popup();
    }

    TEST_CASE("inspector_panel - the Entity section is drawn before the user components and open by default, with "
      "Layer as a row") {
        // editor UX round 2, item 13a (replaces the old order, the entity's own components collapsed below the ones it
        // was given): the entity block, the Entity section with the Layer row, then Transform and Sprite.
        editor_test::headless_editor editor = {};
        editor.context().scene_manager().layers().set_name(0, core::string_id::intern("Default"));
        const std::string parent = editor.create_entity("Parent");
        const std::string guid = editor.create_entity("Child", parent);
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "layer"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *block = record().find(inspector_panel::ENTITY_BLOCK_KEY);
        const kit::record_item *entitySection = section_of(ENTITY_SECTION);
        const kit::record_item *transform = section_of(TRANSFORM);
        const kit::record_item *sprite = section_of(SPRITE);
        REQUIRE(block != nullptr);
        REQUIRE(entitySection != nullptr);
        REQUIRE(transform != nullptr);
        REQUIRE(sprite != nullptr);
        CHECK(text_of(*entitySection) == "Entity");
        // Styled as a component's section, right under the entity block and its line.
        CHECK(entitySection->fill == kit::colour_token::HEAD);
        CHECK(entitySection->bounds.min.y == doctest::Approx(block->bounds.max.y + 1.0f));
        CHECK(transform->bounds.min.y > entitySection->bounds.min.y);
        CHECK(sprite->bounds.min.y > entitySection->bounds.min.y);
        // Open by default: the Layer row, a property row like any field's, its value a dropdown naming the layer.
        const kit::record_item *layer = row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY);
        REQUIRE(layer != nullptr);
        CHECK(text_of(*layer) == "Layer");
        CHECK(layer->bounds.max.y < transform->bounds.min.y);
        const kit::record_item *value = inside(kit::widget_kind::DROPDOWN, layer->bounds);
        REQUIRE(value != nullptr);
        CHECK(text_of(*value).find("Default") != std::string_view::npos);
        // Outside Advanced, Layer alone; the entity's own components have no sections, and only the user components
        // count as drawn.
        CHECK(row_in(ENTITY_SECTION, inspector_panel::GUID_KEY) == nullptr);
        CHECK(in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, "conjure.scene.parent") == nullptr);
        for (const std::string_view own : {NAME, std::string_view("conjure.scene.guid"), LAYER}) {
            CAPTURE(own);
            CHECK(section_of(own) == nullptr);
        }
        CHECK(panel.components_drawn() == 2);
        // Collapsed, it stays as it is left, for another entity too.
        activate(editor, panel, scope, entitySection->id);
        CHECK(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY) == nullptr);
        const std::string other = editor.create_entity("Other");
        select(editor, other);
        draw(editor, panel, scope);
        CHECK(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY) == nullptr);
        activate(editor, panel, scope, section_of(ENTITY_SECTION)->id);
        CHECK(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY) != nullptr);
    }

    TEST_CASE("inspector_panel - resting on a property says what it does, and a right click copies its exact name") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Crate");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        panel.set_advanced(true);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        constexpr std::string_view CAMERA = "conjure.renderer.camera";
        struct property {
            std::string_view section = {};
            std::string_view key = {};          // the row's or the group's
            std::string_view component = {};    // the field's type
            std::string_view field = {};
            std::string_view name = {};         // what the menu copies
        };
        // A number, a vector, a choice, an asset, a flag, a group, a field inside it, the Layer row and the read-only
        // Guid.
        constexpr std::array<property, 9> PROPERTIES = {{
            {SPRITE, "/order", SPRITE, "order", "order"},
            {TRANSFORM, "/position", TRANSFORM, "position", "position"},
            {SPRITE, "/space", SPRITE, "space", "space"},
            {SPRITE, "/texture", SPRITE, "texture", "texture"},
            {CAMERA, "/isMain", CAMERA, "isMain", "isMain"},
            {CAMERA, "/cameraData", CAMERA, "cameraData", "cameraData"},
            {CAMERA, "/cameraData/projection", "conjure.renderer.camera_data", "projection", "cameraData.projection"},
            {ENTITY_SECTION, inspector_panel::LAYER_KEY, LAYER, "index", "layer.index"},
            {ENTITY_SECTION, inspector_panel::GUID_KEY, "conjure.scene.guid", "value", "guid.value"},
        }};
        const ecs::component_registry &registry = editor.context().components();
        const ecs::component_id cameraId = registry.find(core::string_id(CAMERA));
        const core::reflect::type_info *camera = access::reflection_of(registry, cameraId);
        REQUIRE(camera != nullptr);
        for (const property &entry : PROPERTIES) {
            CAPTURE(entry.key);
            const core::reflect::type_info *type =
              access::reflection_of(registry, registry.find(core::string_id(entry.component)));
            if (type == nullptr) {
                type = camera->find_field("cameraData")->structType;
            }
            REQUIRE(type != nullptr);
            const core::reflect::field_info *field = type->find_field(entry.field);
            REQUIRE(field != nullptr);
            const std::string_view reflected = help::field_text(*type, *field);
            REQUIRE_FALSE(reflected.empty());
            const std::string_view text = entry.component == LAYER ?
              "Object Layer for finding objects in scripts. Set Collision Layer on the physics component." : reflected;
            const auto label = [&]() {
                const kit::record_item *row = row_in(entry.section, entry.key);
                if (row == nullptr) {
                    row = in_section(entry.section, kit::widget_kind::PROPERTY_GROUP, entry.key);
                }
                REQUIRE(row != nullptr);
                // The label is on the row's first line; a texture's row has two.
                return math::vec2(row->bounds.min.x + 40.0f, row->bounds.min.y + 11.0f);
            };
            const math::vec2 over = label();
            ImGui::GetIO().AddMousePosEvent(over.x, over.y);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, panel, scope);
            }
            const std::span<const kit::record_item> items = record().items();
            CHECK(std::any_of(items.begin(), items.end(), [&](const kit::record_item &item) {
                return text_of(item) == text;
            }));
            gClipboard.clear();
            right_click(editor, panel, scope, label());
            click_menu_item(editor, panel, scope, COPY_FIELD_NAME_ITEM);
            CHECK(gClipboard == entry.name);
        }
    }

    TEST_CASE("inspector_panel - the copied names of the entity's own components in Advanced say which component") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string leaf = editor.create_entity("Leaf", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, leaf);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        panel.set_advanced(true);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> ROWS = {{
            {"/value", "parent.value"},
            {"/siblingIndex", "parent.siblingIndex"},
            {"/assetGuid", "prefab_link.assetGuid"},
        }};
        for (const auto &[key, name] : ROWS) {
            const kit::record_item *row = row_in(ENTITY_SECTION, key);
            REQUIRE_MESSAGE(row != nullptr, key);
            gClipboard.clear();
            right_click(editor, panel, scope, math::vec2(row->bounds.min.x + 40.0f, row->bounds.centre().y));
            click_menu_item(editor, panel, scope, COPY_FIELD_NAME_ITEM);
            CHECK(gClipboard == name);
        }
    }

    TEST_CASE("inspector_panel - a field of a component a game's own module brings shows the tooltip the module gave "
      "it, to an AI tool as well") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view TOOLTIP = "How loud the mixer is.";
        const kit::record_item *row = row_in(MIXER, "/volume");
        REQUIRE(row != nullptr);
        ImGui::GetIO().AddMousePosEvent(row->bounds.min.x + 40.0f, row->bounds.centre().y);
        for (int frame = 0; frame < 60; ++frame) {
            draw(editor, panel, scope);
        }
        const std::span<const kit::record_item> items = record().items();
        CHECK(std::any_of(items.begin(), items.end(), [&](const kit::record_item &item) {
            return text_of(item) == TOOLTIP;
        }));
        const core::json::document type = editor.ok(
          "reflection.type",
          core::json::object({{"name", std::string(MIXER)}})
        );
        const core::json::value fields = type.root()["type"]["fields"];
        CHECK(fields[0]["name"].as_string() == "volume");
        CHECK(fields[0]["attributes"]["tooltip"].as_string() == TOOLTIP);
        // One the module says nothing about has none.
        CHECK(fields[1]["name"].as_string() == "tone");
        CHECK_FALSE(fields[1]["attributes"].contains("tooltip"));
    }

    TEST_CASE("inspector_panel - the copied name of a list's element and of a field inside it says which one") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages")->id);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/weights")->id);
        capture_clipboard();
        const auto copied = [&](kit::widget_kind kind, std::string_view key) {
            const kit::record_item *item = in_section(MIXER, kind, key);
            REQUIRE_MESSAGE(item != nullptr, key);
            const math::vec2 at(item->bounds.min.x + 60.0f, item->bounds.centre().y);
            gClipboard.clear();
            right_click(editor, panel, scope, at);
            click_menu_item(editor, panel, scope, COPY_FIELD_NAME_ITEM);
            return gClipboard;
        };
        CHECK(copied(kit::widget_kind::PROPERTY_ROW, "/weights/2") == "weights[2]");
        CHECK(copied(kit::widget_kind::PROPERTY_ROW, "/stages/1/high") == "stages[1].high");
        CHECK(copied(kit::widget_kind::PROPERTY_GROUP, "/stages/1") == "stages[1]");
        CHECK(copied(kit::widget_kind::PROPERTY_GROUP, "/stages") == "stages");
    }

    TEST_CASE("inspector_panel - Advanced off hides the guid and the entity's metadata, on shows them in the Entity "
      "section") {
        // editor UX round 2, item 13.
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const std::string child = editor.create_entity("Leaf", root);
        select(editor, child);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const scene::scene &scene = editor.scene();
        const ecs::entity leaf = scene.find_guid(uuid_of(child));
        REQUIRE(scene.world().has_raw(leaf, scene.ids().parent));
        // Which of the own components the leaf of an instance has: its parent link and its prefab link at least.
        std::vector<std::string_view> own = {"conjure.scene.parent"};
        if (scene.world().has_raw(leaf, scene.ids().prefabLink)) {
            own.push_back("conjure.scene.prefab_link");
        }
        if (scene.world().has_raw(leaf, scene.ids().prefabInstance)) {
            own.push_back("conjure.scene.prefab_instance");
        }
        const auto shown = [&]() {
            usize count = row_in(ENTITY_SECTION, inspector_panel::GUID_KEY) != nullptr ? 1 : 0;
            for (const std::string_view component : own) {
                if (in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, component) != nullptr) {
                    ++count;
                }
            }
            return count;
        };
        CHECK_FALSE(panel.advanced());
        CHECK(shown() == 0);
        REQUIRE(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY) != nullptr);
        // Advanced on, through the settings menu.
        activate(editor, panel, scope, record().find(inspector_panel::SETTINGS_KEY)->id);
        click_menu_item(editor, panel, scope, inspector_panel::ADVANCED_ITEM);
        CHECK(panel.advanced());
        draw(editor, panel, scope);
        CHECK(shown() == own.size() + 1);
        // After Layer, in the Entity section, before the user components.
        const kit::record_item *guidRow = row_in(ENTITY_SECTION, inspector_panel::GUID_KEY);
        REQUIRE(guidRow != nullptr);
        CHECK(guidRow->bounds.min.y > row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY)->bounds.min.y);
        CHECK(guidRow->bounds.max.y < section_of(TRANSFORM)->bounds.min.y);
        // The parent link's own rows: its link, an entity reference naming the root.
        const kit::record_item *link = row_in(ENTITY_SECTION, "/value");
        REQUIRE(link != nullptr);
        const kit::record_item *reference = inside(kit::widget_kind::DROPDOWN, link->bounds);
        REQUIRE(reference != nullptr);
        CHECK(text_of(*reference).find("Cell") != std::string_view::npos);
        CHECK(reference->fill == kit::colour_token::CLEAR);
        // Off again, through the menu: hidden.
        activate(editor, panel, scope, record().find(inspector_panel::SETTINGS_KEY)->id);
        click_menu_item(editor, panel, scope, inspector_panel::ADVANCED_ITEM);
        CHECK_FALSE(panel.advanced());
        draw(editor, panel, scope);
        CHECK(shown() == 0);
    }

    TEST_CASE("inspector_panel - the Layer row names the entity's layer and sets another through its component, one "
      "undo") {
        // editor UX round 2, item 13a (the Layer slot on the guid's line becomes the Entity section's Layer row): the
        // entity had no layer component, so the choice adds it, and one undo takes it away again.
        editor_test::headless_editor editor = {};
        editor.context().scene_manager().layers().set_name(0, core::string_id::intern("Default"));
        editor.context().scene_manager().layers().set_name(3, core::string_id::intern("Water"));
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        CHECK(inspector_panel::layer_name(editor.context(), 0) == "Default");
        CHECK(inspector_panel::layer_name(editor.context(), 3) == "Water");
        CHECK(inspector_panel::layer_name(editor.context(), 7) == "Layer 7");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto layer_field = [&]() {
            const kit::record_item *row = row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY);
            REQUIRE(row != nullptr);
            const kit::record_item *field = inside(kit::widget_kind::DROPDOWN, row->bounds);
            REQUIRE(field != nullptr);
            return field;
        };
        CHECK(text_of(*layer_field()).find("Default") != std::string_view::npos);

        // Its list names every layer; Water (3) adds the layer component, as the entity had none.
        CHECK_FALSE(has_component(editor, guid, "conjure.scene.layer"));
        const usize undoBefore = editor.context().undo().size();
        activate(editor, panel, scope, layer_field()->id);
        const kit::record_item *water = nullptr;
        usize rows = 0;
        for (const kit::record_item &item : record().items()) {
            if (item.kind != kit::widget_kind::LIST_ROW) {
                continue;
            }
            ++rows;
            if (text_of(item).find("Water") != std::string_view::npos) {
                water = &item;
            }
        }
        // editor UX round 2, item 13a: the Layer row's enum list scrolls, so only its first rows are drawn; Water (3)
        // is among them.
        CHECK(rows > 3);
        CHECK(rows <= scene::layer_table::LAYER_COUNT);
        REQUIRE(water != nullptr);
        activate(editor, panel, scope, water->id);
        CHECK(has_component(editor, guid, "conjure.scene.layer"));
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 3);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        draw(editor, panel, scope);
        CHECK(text_of(*layer_field()).find("Water") != std::string_view::npos);
        // Undo takes the component away again, as the entity was.
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, guid, "conjure.scene.layer"));
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 0);
    }

    TEST_CASE("inspector_panel - the prefab banner keeps its path outside Advanced") {
        // editor UX round 2, item 13: Advanced hides internal ids, never the prefab's path.
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        for (const bool advanced : {false, true}) {
            CAPTURE(advanced);
            panel.set_advanced(advanced);
            draw(editor, panel, scope);
            const kit::record_item *banner = record().find("prefab");
            REQUIRE(banner != nullptr);
            const kit::record_item *path = inside(kit::widget_kind::LABEL, banner->bounds, 1);
            REQUIRE(path != nullptr);
            CHECK(text_of(*path) == "prefabs/cell");
        }
    }

    TEST_CASE("inspector_panel - #487 texture search filters compatible tiles and rejects a stale pick") {
        editor_test::headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "crate.png");
        (void) editor_test::write_tiny_png(assets / "wall.png");
        (void) editor_test::write_silent_wav(assets / "crate.wav", 0.1);
        const auto crate = editor.ok("asset.import", core::json::object({{"source", "crate.png"}}));
        (void) editor.ok("asset.import", core::json::object({{"source", "wall.png"}}));
        (void) editor.ok("asset.import", core::json::object({{"source", "crate.wav"}}));
        const auto owner = editor.create_entity("Owner");
        const auto other = editor.create_entity("Other");
        for (const auto &id : {owner, other}) {
            (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "sprite"}}));
        }
        select(editor, owner);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(SPRITE, "/texture"));
        const auto &slot = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::ASSET_SLOT, row.bounds));
        CHECK(slot.bounds.height() >= 44.0f);
        const auto steps = editor.context().undo().size();
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find("slot_pick")).id);
        kit_test::type_text("CRATE");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(record().count(kit::widget_kind::GRID_TILE) == 1);
        u32 tile = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::GRID_TILE) {
                tile = item.id;
            }
        }
        REQUIRE(tile != 0);
        SUBCASE("changed selection") {
            select(editor, other);
            activate(editor, panel, scope, tile);
            CHECK(editor.context().undo().size() == steps);
        }
        SUBCASE("pick and clear") {
            activate(editor, panel, scope, tile);
            const auto get = [&] {
                const auto data = editor.ok("component.get", core::json::object({{"entity", owner}, {"path", SPRITE}}));
                return std::string(data.root()["value"]["texture"].as_string());
            };
            REQUIRE(get() == crate.root()["uuid"].as_string());
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find("slot_clear")).id);
            CHECK(get() != crate.root()["uuid"].as_string());
            CHECK(editor.context().undo().size() == steps + 2);
            (void) editor.ok("history.undo");
            CHECK(get() == crate.root()["uuid"].as_string());
            (void) editor.ok("history.redo");
            CHECK(get() != crate.root()["uuid"].as_string());
        }
    }


    TEST_CASE("inspector_panel - an asset slot shows its asset's name outside Advanced and its guid in Advanced") {
        // editor UX round 2, item 13.
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "textures" / "crate.png");
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", "textures/crate.png"}})
        );
        const std::string asset = std::string(imported.root()["uuid"].as_string());
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "sprite.texture"}, {"value", asset}})
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto slot_text = [&]() {
            const kit::record_item *row = row_in(SPRITE, "/texture");
            REQUIRE(row != nullptr);
            const kit::record_item *field = inside(kit::widget_kind::TEXT_FIELD, row->bounds);
            REQUIRE(field != nullptr);
            return std::string(text_of(*field));
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(slot_text().find("crate.png") != std::string::npos);
        CHECK(slot_text().find(asset) == std::string::npos);
        panel.set_advanced(true);
        draw(editor, panel, scope);
        CHECK(slot_text().find(asset) != std::string::npos);
        CHECK(slot_text().find("crate.png") == std::string::npos);
    }

    TEST_CASE("inspector_panel - Alt+click on the Layer row in play pins the layer index, kept at Stop") {
        // editor UX round 2, items 13a and 14d.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "layer"}, {"value", core::json::object({{"index", 2}})}})
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(row_pin(ENTITY_SECTION, inspector_panel::LAYER_KEY) == 0);
        alt_click_row(editor, panel, scope, ENTITY_SECTION, inspector_panel::LAYER_KEY);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        CHECK(pins(editor)[0].component == LAYER);
        CHECK(pins(editor)[0].pointer == "/index");
        // The row shows its pin now, and its dropdown the persisted mark.
        CHECK(row_pin(ENTITY_SECTION, inspector_panel::LAYER_KEY) != 0);
        const kit::record_item *layerRow = row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY);
        REQUIRE(layerRow != nullptr);
        const kit::record_item *layerField = inside(kit::widget_kind::DROPDOWN, layerRow->bounds);
        REQUIRE(layerField != nullptr);
        CHECK(layerField->line == kit::colour_token::PERSIST);
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "layer.index"}, {"value", 5}})
        );
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 5);
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == entries + 1);
        CHECK(history.back()->label == "Persist from play (1)");
        (void) editor.ok("history.undo");
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 2);
    }

    TEST_CASE("inspector_panel - a layer pin reveals the Layer row") {
        // editor UX round 2, item 13a: the layer is the Entity section's Layer row, opened on the way.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "layer"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        activate(editor, panel, scope, section_of(ENTITY_SECTION)->id);
        REQUIRE(row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY) == nullptr);
        SUBCASE("a field pin of its index") {
            (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "layer.index"}}));
        }
        SUBCASE("a component pin of the layer") {
            (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"component", "layer"}}));
        }
        REQUIRE(pins(editor).size() == 1);
        panel.reveal_pin(pins(editor)[0]);
        CHECK(panel.reveal().section() == ENTITY_SECTION);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *layer = row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY);
        REQUIRE(layer != nullptr);
        CHECK(panel.reveal().highlighted() == layer->id);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - the Entity section pin persists name and layer at Stop as one undo entry and unpins "
      "both, a pin on the Layer row alone shows it PARTIAL, an ENTITY pin makes it COVERED and inert") {
        // editor UX round 2, item 13a.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "layer"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto section_pin = [&]() -> const kit::record_item * {
            const kit::record_item *header = section_of(ENTITY_SECTION);
            REQUIRE(header != nullptr);
            return inside(kit::widget_kind::PIN_TOGGLE, header->bounds);
        };
        REQUIRE(section_pin() != nullptr);
        // Named by what it persists.
        CHECK(text_of(*section_pin()).find("Persist the entity's settings (") == 0);
        CHECK(text_of(*section_pin()).find("name") != std::string_view::npos);
        CHECK(text_of(*section_pin()).find("layer") != std::string_view::npos);

        SUBCASE("pinned, kept at Stop as one undo entry") {
            activate(editor, panel, scope, section_pin()->id);
            REQUIRE(pins(editor).size() == 2);
            for (const persist_entry &entry : pins(editor)) {
                CHECK(entry.scope == persist_scope::COMPONENT);
                CHECK((entry.component == NAME || entry.component == LAYER));
            }
            CHECK(text_of(*section_pin()) == "Stop persisting the entity's settings");
            (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Played"}}));
            (void) editor.ok(
              "component.set",
              core::json::object({{"entity", guid}, {"path", "layer.index"}, {"value", 4}})
            );
            const core::json::document stopped = editor.ok("play.stop");
            CHECK(stopped.root()["applied"].as_u64() == 2);
            const ecs::entity entity = editor.scene().find_guid(uuid_of(guid));
            CHECK(editor.scene().name_of(entity).view() == "Played");
            CHECK(editor.scene().layer_of(entity) == 4);
            const std::vector<const undo_entry *> history = editor.context().undo().entries();
            REQUIRE(history.size() == entries + 1);
            CHECK(history.back()->label.starts_with("Persist from play"));
            (void) editor.ok("history.undo");
            const ecs::entity undone = editor.scene().find_guid(uuid_of(guid));
            CHECK(editor.scene().name_of(undone).view() == "Thing");
            CHECK(editor.scene().layer_of(undone) == 0);
        }
        SUBCASE("pressed again, both unpinned") {
            activate(editor, panel, scope, section_pin()->id);
            REQUIRE(pins(editor).size() == 2);
            activate(editor, panel, scope, section_pin()->id);
            CHECK(pins(editor).empty());
            (void) editor.ok("play.stop");
        }
        SUBCASE("a Layer row pin alone: PARTIAL, its press pins both") {
            alt_click_row(editor, panel, scope, ENTITY_SECTION, inspector_panel::LAYER_KEY);
            REQUIRE(pins(editor).size() == 1);
            // Collapsed, a PARTIAL pin shows in persist (open, plain, as the rows carry theirs).
            activate(editor, panel, scope, section_of(ENTITY_SECTION)->id);
            REQUIRE(section_pin() != nullptr);
            CHECK(section_pin()->text == kit::colour_token::PERSIST);
            CHECK(text_of(*section_pin()).find("Persist the entity's settings (") == 0);
            activate(editor, panel, scope, section_pin()->id);
            REQUIRE(pins(editor).size() == 2);
            for (const persist_entry &entry : pins(editor)) {
                CHECK(entry.scope == persist_scope::COMPONENT);
            }
            (void) editor.ok("play.stop");
        }
        SUBCASE("an ENTITY pin: COVERED, its press does nothing") {
            activate(editor, panel, scope, entity_pin());
            REQUIRE(pins(editor).size() == 1);
            REQUIRE(pins(editor)[0].scope == persist_scope::ENTITY);
            REQUIRE(section_pin() != nullptr);
            CHECK(section_pin()->text == kit::colour_token::PERSIST);
            CHECK(text_of(*section_pin()).find("wider pin") != std::string_view::npos);
            activate(editor, panel, scope, section_pin()->id);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("inspector_panel - the banner counts the overrides Revert drops, and Revert drops them as one undo") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // Counted once for the revision, whatever the frames drawn.
        const u32 counted = panel.override_counts();
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == counted);
        // An added component is an override; a new name is not (Revert keeps the root's name).
        (void) editor.ok("component.add", core::json::object({{"entity", root}, {"type", "sprite"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", root}, {"name", "Renamed"}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() > counted);
        const kit::record_item *banner = record().find("prefab");
        REQUIRE(banner != nullptr);
        const kit::record_item *count = inside(kit::widget_kind::LABEL, banner->bounds, 2);
        REQUIRE(count != nullptr);
        CHECK(text_of(*count) == "1 override");
        CHECK(count->text == kit::colour_token::MUTED);
        CHECK(count->bounds.max.x <= banner->bounds.max.x);
        const kit::record_item *revert = record().find(inspector_panel::REVERT_PREFAB_KEY);
        REQUIRE(revert != nullptr);
        CHECK_FALSE(revert->has(kit::item_state_flags::DISABLED));
        const usize undoBefore = editor.context().undo().size();
        activate(editor, panel, scope, revert->id);
        CHECK_FALSE(has_component(editor, root, SPRITE));
        CHECK(editor.scene().name_of(editor.scene().find_guid(uuid_of(root))).view() == "Renamed");
        CHECK(editor.context().undo().size() == undoBefore + 1);
        draw(editor, panel, scope);
        CHECK(record().find(inspector_panel::REVERT_PREFAB_KEY)->has(kit::item_state_flags::DISABLED));
        (void) editor.ok("history.undo");
        CHECK(has_component(editor, root, SPRITE));
    }

    TEST_CASE("regression - #376 the Inspector stays quiet during a successful prefab rebuild") {
        editor_test::headless_editor editor = {};
        editor_test::reload_prefab fixture(editor);
        select(editor, fixture.root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);

        const testing::log_capture logs;
        fixture.begin_rebuild();
        draw(editor, panel, scope);
        const auto &apply = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::APPLY_PREFAB_KEY));
        CHECK(apply.has(kit::item_state_flags::DISABLED));
        fixture.finish_rebuild();
        draw(editor, panel, scope);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Cannot compare overrides"));
        const auto &untouched = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::APPLY_PREFAB_KEY));
        CHECK(untouched.has(kit::item_state_flags::DISABLED));
        (void) editor.ok("component.add", core::json::object({{"entity", fixture.root}, {"type", "sprite"}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &ready = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::APPLY_PREFAB_KEY));
        CHECK_FALSE(ready.has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("regression - #376 the Inspector drops cached overrides until a complete prefab reloads") {
        editor_test::headless_editor editor = {};
        editor_test::reload_prefab fixture(editor);
        (void) editor.ok("component.add", core::json::object({{"entity", fixture.root}, {"type", "sprite"}}));
        select(editor, fixture.root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        constexpr std::array ACTIONS = {inspector_panel::REVERT_PREFAB_KEY, inspector_panel::APPLY_PREFAB_KEY};
        const auto checkBanner = [&](bool incomplete) {
            const kit::record_item &banner = CONJURE_REQUIRE_NOT_NULL(record().find("prefab"));
            const kit::record_item *count = inside(kit::widget_kind::LABEL, banner.bounds, 2);
            if (incomplete) {
                CHECK(count == nullptr);
            } else {
                REQUIRE(count != nullptr);
                CHECK(text_of(*count) == "1 override");
            }
            for (const std::string_view key : ACTIONS) {
                CAPTURE(key);
                const kit::record_item &button = CONJURE_REQUIRE_NOT_NULL(record().find(key));
                CHECK(button.has(kit::item_state_flags::DISABLED) == incomplete);
            }
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        checkBanner(false);
        const u64 revision = editor.context().revision();
        const u32 counted = panel.override_counts();
        draw(editor, panel, scope);
        REQUIRE(panel.override_counts() == counted);

        // The cached positive count is already stale during the reread, before the failure is published.
        fixture.strip();
        const testing::log_capture logs;
        draw(editor, panel, scope);
        checkBanner(true);
        CHECK(panel.override_counts() == counted);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Cannot compare overrides"));
        fixture.fail_read();
        REQUIRE(editor.context().revision() == revision);
        for (const std::string_view key : ACTIONS) {
            CAPTURE(key);
            scope.set_mouse(CONJURE_REQUIRE_NOT_NULL(record().find(key)).bounds.centre(), false);
            for (i32 frame = 0; frame < 41; ++frame) {
                draw(editor, panel, scope);
            }
            checkBanner(true);
            const auto items = record().items();
            CHECK(std::any_of(items.begin(), items.end(), [](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL &&
                  text_of(item).find("incomplete after a code module change") != std::string_view::npos;
            }));
        }
        CHECK(panel.override_counts() == counted);
        const std::string uuid = fixture.id.to_string();
        u32 warnings = 0;
        for (const std::string &message : logs.messages(core::log_level::WARN)) {
            if (message.find("overrides") != std::string::npos && message.find(uuid) != std::string::npos) {
                ++warnings;
            }
        }
        CHECK(warnings == 1);

        // A complete publication alone restores both controls and counts the real override once.
        fixture.repair();
        REQUIRE(editor.context().revision() == revision);
        draw(editor, panel, scope);
        checkBanner(false);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == counted + 1);
    }

    TEST_CASE("regression - phase4a data-4 the banner does not count its overrides every frame of play or of a drag") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", root}, {"type", "sprite"}}));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto overrides_shown = [&] {
            const kit::record_item *banner = record().find("prefab");
            REQUIRE(banner != nullptr);
            const kit::record_item *count = inside(kit::widget_kind::LABEL, banner->bounds, 2);
            return count != nullptr ? std::string(text_of(*count)) : std::string();
        };
        CHECK(overrides_shown() == "1 override");
        // A drag of 12 frames, a command each frame: no count while the revision moves, one once it held a frame.
        const u32 beforeDrag = panel.override_counts();
        for (int frame = 0; frame < 12; ++frame) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", root},
              {"path", "transform.position"},
              {"value", core::json::array({static_cast<f32>(frame), 0.0f, 0.0f})},
            }));
            draw(editor, panel, scope);
        }
        CHECK(panel.override_counts() == beforeDrag);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == beforeDrag + 1);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == beforeDrag + 1);
        // Playing: 60 simulated frames are counted at most every OVERRIDE_RECOUNT_FRAMES of them.
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const u32 beforePlay = panel.override_counts();
        for (int frame = 0; frame < 60; ++frame) {
            editor.context().play().tick();
            draw(editor, panel, scope);
        }
        const u32 counted = panel.override_counts() - beforePlay;
        CHECK(counted >= 60 / inspector_panel::OVERRIDE_RECOUNT_FRAMES - 1);
        CHECK(counted <= 60 / inspector_panel::OVERRIDE_RECOUNT_FRAMES + 1);
        CHECK(overrides_shown() == "1 override");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector - Stop takes back the override count of what was changed while playing (#395)") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("component.add", core::json::object({{"entity", root}, {"type", "sprite"}}));
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto overrides_shown = [&] {
            for (int frame = 0; frame < 3; ++frame) {
                draw(editor, panel, scope);
            }
            const kit::record_item &banner = CONJURE_REQUIRE_NOT_NULL(record().find("prefab"));
            const kit::record_item *count = inside(kit::widget_kind::LABEL, banner.bounds, 2);
            return count != nullptr ? std::string(text_of(*count)) : std::string();
        };
        CHECK(overrides_shown() == "");
        (void) editor.ok("play.start");
        (void) editor.ok("component.set", core::json::object({
          {"entity", root},
          {"path", "sprite.size"},
          {"value", core::json::array({3.0f, 3.0f})},
        }));
        CHECK(overrides_shown() == "1 override");
        (void) editor.ok("play.stop");
        CHECK(overrides_shown() == "");
    }

    TEST_CASE("regression - phase4a data-5 a new version of the prefab asset is counted again without a command") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, root);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const u32 counted = panel.override_counts();
        const scene::scene &scene = editor.scene();
        const scene::prefab_instance *instance =
          scene.world().get<scene::prefab_instance>(scene.find_guid(uuid_of(root)));
        REQUIRE(instance != nullptr);
        const u32 version = instance->prefab.version();
        const u64 revision = editor.context().revision();
        // The asset reloads (another tool wrote the file, a hot reload): its version moves, no command runs.
        REQUIRE(editor.context().assets() != nullptr);
        editor.context().assets()->reload(instance->prefab.id());
        // The reload runs on a job-system worker and is published by a later frame: the wait is bounded by time, not
        // by frames (code sweep FT2).
        (void) editor_test::pump_until(
          editor,
          [instance, version]() { return instance->prefab.version() != version; }
        );
        REQUIRE(instance->prefab.version() != version);
        REQUIRE(editor.context().revision() == revision);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == counted + 1);
        draw(editor, panel, scope);
        CHECK(panel.override_counts() == counted + 1);
    }

    TEST_CASE("regression - phase4a data-8 the Layer row sets the layer an entity already has, one undo step") {
        // editor UX round 2, item 13a: retargeted from the Layer slot to the Entity section's Layer row; the intent is
        // kept (component.set on the component the entity has, never component.add, one undo step).
        editor_test::headless_editor editor = {};
        editor.context().scene_manager().layers().set_name(3, core::string_id::intern("Water"));
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "layer"}, {"value", core::json::object({{"index", 2}})}})
        );
        REQUIRE(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 2);
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto layer_field = [&]() {
            const kit::record_item *row = row_in(ENTITY_SECTION, inspector_panel::LAYER_KEY);
            REQUIRE(row != nullptr);
            const kit::record_item *field = inside(kit::widget_kind::DROPDOWN, row->bounds);
            REQUIRE(field != nullptr);
            return field;
        };
        CHECK(text_of(*layer_field()).find("Layer 2") != std::string_view::npos);
        const usize undoBefore = editor.context().undo().size();
        const testing::log_capture logs;
        activate(editor, panel, scope, layer_field()->id);
        const kit::record_item *water = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW && text_of(item).find("Water") != std::string_view::npos) {
                water = &item;
            }
        }
        REQUIRE(water != nullptr);
        activate(editor, panel, scope, water->id);
        // Set on the component it has (component.add would refuse an existing one with a WARN): index 3, one step.
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 3);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        draw(editor, panel, scope);
        CHECK(text_of(*layer_field()).find("Water") != std::string_view::npos);
        // Undo puts index 2 back and keeps the component.
        (void) editor.ok("history.undo");
        CHECK(has_component(editor, guid, LAYER));
        CHECK(editor.scene().layer_of(editor.scene().find_guid(uuid_of(guid))) == 2);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - phase4a data-3 a script attached in play dots its rows, a field-less one its open header") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Mover", {"speed"});
        register_script_class(editor, "Game.Counter", {"count"});
        register_script_class(editor, "Game.Empty", {});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Mover"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        // Attached in play (a field set): the second entry has no counterpart at play.start.
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.Counter"},
            {"fields", core::json::object({{"count", 5}})},
          })
        );
        editor.pump(1);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view SECOND = "conjure.scripting.script_component[1]";
        constexpr std::string_view THIRD = "conjure.scripting.script_component[2]";
        REQUIRE(section_of(SECOND) != nullptr);
        // Its rows say it, so its open header does not; the first script, unchanged, says nothing.
        const kit::record_item *count = row_in(SECOND, "/scripts/1/fields/count");
        REQUIRE(count != nullptr);
        CHECK(inside(kit::widget_kind::DOT, count->bounds) != nullptr);
        CHECK(inside(kit::widget_kind::DOT, section_of(SECOND)->bounds) == nullptr);
        REQUIRE(section_of(SCRIPT_SECTION) != nullptr);
        CHECK(inside(kit::widget_kind::DOT, section_of(SCRIPT_SECTION)->bounds) == nullptr);
        // A script of no fields attached in play: no row can say it, so the open header does.
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Empty"}}));
        editor.pump(1);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(section_of(THIRD) != nullptr);
        CHECK(inside(kit::widget_kind::DOT, section_of(THIRD)->bounds) != nullptr);
        (void) editor.ok("play.stop");
    }
#endif

    /*-----------------------------------------------------------------------*/
    // Editing

    TEST_CASE("inspector_panel - a value typed in play is logged as the Inspector's, the UI's origin put back after") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Edited");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        const kit::record_item *x = inside(kit::widget_kind::NUMBER_FIELD, position->bounds);
        REQUIRE(x != nullptr);
        type_into(editor, panel, scope, x->id, "2.5");
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(2.5f));
        REQUIRE(pins(editor).size() == 1);
        CHECK(editor.context().play().changed_by(pins(editor)[0]) == edit_origin::INSPECTOR);
        CHECK(editor.context().play().ui_origin() == edit_origin::EDITOR);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a typed value goes through component.set as one undo entry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Edited");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const usize entries = editor.context().undo().entries().size();
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        const kit::record_item *x = inside(kit::widget_kind::NUMBER_FIELD, position->bounds);
        REQUIRE(x != nullptr);
        type_into(editor, panel, scope, x->id, "4.5");
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(4.5f));
        CHECK(editor.context().undo().entries().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(0.0f));
    }

    TEST_CASE("inspector_panel - a sum typed for several objects counts with each one's own number, as one undo step") {
        editor_test::headless_editor editor = {};
        const std::vector<std::string> cells = {
          editor.create_entity("First"), editor.create_entity("Second"), editor.create_entity("Third"),
        };
        move_to(editor, cells[0], 1.0f, 7.0f, 0.0f);
        move_to(editor, cells[1], 10.0f, 8.0f, 0.0f);
        move_to(editor, cells[2], 100.0f, 9.0f, 0.0f);
        select_all(editor, cells);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto xs = [&] {
            return std::array<f32, 3>{
              position_of(editor, cells[0]).root()[0].as_f32(),
              position_of(editor, cells[1]).root()[0].as_f32(),
              position_of(editor, cells[2]).root()[0].as_f32(),
            };
        };
        const auto type = [&](const char *text) {
            type_into(editor, panel, scope, number_in(TRANSFORM, "/position", 0).id, text);
        };
        const undo_stack &undo = editor.context().undo();
        const usize entries = undo.size();
        type("— -5");
        CHECK(xs() == std::array<f32, 3>{-4.0f, 5.0f, 95.0f});
        CHECK(undo.size() == entries + 1);
        // The other axes stay each object's own.
        CHECK(position_of(editor, cells[0]).root()[1].as_f32() == 7.0f);
        CHECK(position_of(editor, cells[1]).root()[1].as_f32() == 8.0f);
        (void) editor.ok("history.undo");
        CHECK(xs() == std::array<f32, 3>{1.0f, 10.0f, 100.0f});
        // The dash alone, and a text that cannot be read, leave each its own and no undo step.
        const usize undone = undo.size();
        const u64 revision = editor.context().revision();
        draw(editor, panel, scope);
        for (const char *text : {"—", "5-4sdf", "*2", "— / 0", "inf"}) {
            CAPTURE(text);
            type(text);
            CHECK(xs() == std::array<f32, 3>{1.0f, 10.0f, 100.0f});
        }
        CHECK(undo.size() == undone);
        CHECK(editor.context().revision() == revision);
        // A text without the dash replaces every value.
        type("+200");
        CHECK(xs() == std::array<f32, 3>{200.0f, 200.0f, 200.0f});
        type("350+200");
        CHECK(xs() == std::array<f32, 3>{550.0f, 550.0f, 550.0f});
    }

    TEST_CASE("inspector_panel - an object that cannot take a sum leaves every selected object as it was") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        std::string field = {};
        std::vector<std::string> values = {};
        const char *text = "";
        SUBCASE("a division by the zero one of them holds") {
            field = "level";
            values = {"0", "4", "2"};
            text = "100 / —";
        }
        SUBCASE("an unsigned number below zero") {
            field = "serial";
            values = {"3", "9", "8"};
            text = "— - 5";
        }
        SUBCASE("a whole number a double cannot tell from its neighbour") {
            field = "serial";
            values = {"9007199254740993", "9", "8"};
            text = "— + 1";
        }
        SUBCASE("one axis of a vector") {
            field = "uvRect";
            values = {"[0,0,1,1]", "[0.5,0,1,1]", "[0.25,0,1,1]"};
            text = "0.5 / —";
        }
        SUBCASE("one channel of a colour") {
            field = "colour";
            values = {"[0,0,1,1]", "[0.5,0,1,1]", "[0.25,0,1,1]"};
            text = "0.5 / —";
        }
        const std::vector<std::string> gauges = make_gauges(editor, field, values);
        select_all(editor, gauges);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const u64 revision = editor.context().revision();
        type_into(editor, panel, scope, number_in(GAUGE, std::format("/{}", field), 0).id, text);
        CHECK(editor.context().revision() == revision);
        for (usize index = 0; index < gauges.size(); ++index) {
            CAPTURE(index);
            const core::json::document kept = value_of(editor, gauges[index], gauge_path(field));
            CHECK(same_json_value(kept.root(), core::json::document::parse(values[index]).value().root()));
        }
    }

    TEST_CASE("inspector_panel - a text typed for several objects gives each what it gives that object alone") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        const auto prefer = [&](std::string_view name, std::string_view form) {
            (void) editor.ok("editor.preferences.set", core::json::object({{name, form}}));
        };
        const std::vector<std::string> colours = {"[0.25,0.5,0.75,1]", "[0.9,0.1,0.3,0.5]", "[0.5,0.25,0.125,1]"};
        SUBCASE("a number") {
            check_typed_alike(editor, "level", {"1", "10.1", "-2.5"}, {{0, "(— + 1) * 2"}});
        }
        SUBCASE("a plain number") {
            check_typed_alike(editor, "level", {"1", "10.1", "-2.5"}, {{0, "7.3"}});
        }
        SUBCASE("an angle stored in radians") {
            check_typed_alike(editor, "turn", {"0.5", "1", "2"}, {{0, "— / 2 + 45°"}});
        }
        SUBCASE("whole numbers, rounded and held within the limits") {
            check_typed_alike(editor, "steps", {"1", "5", "8"}, {{0, "— * 1.5"}});
        }
        SUBCASE("an angle of a rotation") {
            const std::vector<std::string> values = {
              rotation_text(0.0f, 10.0f, 0.0f), rotation_text(20.0f, 30.0f, 5.0f), rotation_text(0.0f, -45.0f, 90.0f),
            };
            typed_step step = {1, "— + 90°"};
            SUBCASE("the second") {}
            SUBCASE("the first") {
                step = {0, "— - 12.5"};
            }
            check_typed_alike(editor, "facing", values, {step});
        }
        SUBCASE("an angle as short as its row shows it") {
            // 9.000005 and 20.000006 degrees, shown as 9 and 20.
            const std::vector<std::string> values = {
              "[0.173648228,0,0,0.98480775]", rotation_text(30.0f, 0.0f, 0.0f), "[0.078459126,0,0,0.99691733]",
            };
            check_typed_alike(editor, "facing", values, {{0, "— * 10000"}});
        }
        SUBCASE("an angle turned twice, past a quarter turn") {
            const std::vector<std::string> values = {
              rotation_text(0.0f, 85.0f, 0.0f), rotation_text(0.0f, 40.0f, 0.0f),
            };
            check_typed_alike(editor, "facing", values, {{1, "— + 10"}, {1, "— + 10"}});
        }
        SUBCASE("an angle past a quarter turn, then less of it") {
            const std::vector<std::string> values = {
              rotation_text(0.0f, 0.0f, 0.0f), rotation_text(20.0f, 0.0f, 0.0f),
            };
            check_typed_alike(editor, "facing", values, {{1, "120"}, {1, "— - 5"}});
        }
        SUBCASE("a number of a quaternion") {
            prefer("rotationForm", "quaternion");
            check_typed_alike(editor, "facing", {"[0,0,0,1]", "[0.6,0,0,0.8]", "[0,1,0,0]"}, {{2, "— + 0.5"}});
        }
        SUBCASE("a rectangle's corner, which takes its size along") {
            check_typed_alike(editor, "uvRect", {"[0,0,1,1]", "[0.25,0,0.5,1]", "[0.5,0.5,1,1]"}, {{0, "— + 0.5"}});
        }
        SUBCASE("a rectangle's size") {
            check_typed_alike(editor, "uvRect", {"[0,0,1,1]", "[0.25,0,0.5,1]", "[0.5,0.5,1,1]"}, {{2, "— / 2"}});
        }
        SUBCASE("a colour, held to 1") {
            check_typed_alike(editor, "colour", colours, {{0, "— + 0.4"}});
        }
        SUBCASE("a colour brighter than white has no limit, the others keep theirs") {
            const std::vector<std::string> values = {"[2,0.5,0.75,1]", "[0.9,0.1,0.3,0.5]", "[0.5,0.25,0.125,1]"};
            check_typed_alike(editor, "colour", values, {{0, "— * 1.5"}});
        }
        SUBCASE("a colour in bytes") {
            prefer("colourForm", "rgba255");
            check_typed_alike(editor, "colour", colours, {{1, "— / 2 + 3"}});
        }
        SUBCASE("a colour as hue, saturation and value") {
            prefer("colourForm", "hsva");
            check_typed_alike(editor, "colour", colours, {{0, "— + 30°"}, {2, "— / 2"}});
        }
        SUBCASE("a grey keeps the hue typed for it") {
            prefer("colourForm", "hsva");
            std::vector<std::string> values = {"[0.25,0.5,0.75,1]", "[0.5,0.5,0.5,1]"};
            SUBCASE("as the last selected") {}
            SUBCASE("beside the last selected") {
                std::swap(values[0], values[1]);
            }
            SUBCASE("beside another grey") {
                values[0] = "[0.7,0.7,0.7,1]";
            }
            SUBCASE("beside the same grey, where no value changes with the hue") {
                values[0] = values[1];
            }
            check_typed_alike(editor, "colour", values, {{0, "120"}, {1, "— / 2 + 50"}});
        }
        SUBCASE("black keeps the hue and the saturation it had") {
            prefer("colourForm", "hsva");
            check_typed_alike(editor, "colour", {"[1,0,0,1]", "[0,0,1,1]", "[0.25,0.5,0.75,1]"}, {{2, "0"}, {2, "50"}});
        }
        SUBCASE("black takes a hue and a saturation before it is any lighter") {
            prefer("colourForm", "hsva");
            const std::vector<std::string> values = {"[0,0,0,1]", "[0,0,1,1]", "[0,0,0,1]"};
            check_typed_alike(editor, "colour", values, {{0, "120"}, {1, "50"}, {2, "50"}});
        }
        SUBCASE("a colour as one number") {
            prefer("colourForm", "integer");
            check_typed_alike(editor, "colour", colours, {{0, "— + 65536"}});
        }
        SUBCASE("the numbers of a transform inside a component") {
            const std::vector<std::string> values = {
              pose_text("[1,2,3]", rotation_text(0.0f, 60.0f, 0.0f)),
              pose_text("[10,2,3]", rotation_text(5.0f, 0.0f, 0.0f)),
            };
            check_typed_alike(editor, "pose", values, {{0, "— - 5"}, {4, "— + 20°"}, {4, "— + 20°"}, {8, "— / 2"}});
        }
        SUBCASE("a number of a transform the last selected object has already") {
            const std::vector<std::string> values = {
              pose_text("[1,2,3]", rotation_text(0.0f, 60.0f, 0.0f)),
              pose_text("[10,2,3]", rotation_text(0.0f, 40.0f, 0.0f)),
            };
            typed_step step = {0, "10"};
            SUBCASE("a position") {}
            SUBCASE("an angle") {
                step = {4, "40"};
            }
            // The scale gives the last selected one a change too.
            check_typed_alike(editor, "pose", values, {step, {8, "— / 2"}});
        }
    }

    TEST_CASE("inspector_panel - each selected object keeps the angles typed for its rotation") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        std::string field = "facing";
        usize first = 0;                // the number of the rotation's X in the row
        const auto make = [&](f32 one, f32 other) {
            std::vector<std::string> values = {rotation_text(0.0f, one, 0.0f), rotation_text(0.0f, other, 0.0f)};
            if (field == "pose") {
                for (std::string &value : values) {
                    value = pose_text("[1,2,3]", value);
                }
            }
            return make_gauges(editor, field, values);
        };
        const auto number = [&](usize axis) {
            return number_in(GAUGE, std::format("/{}", field), first + axis).id;
        };
        const auto type = [&](usize axis, const char *text) {
            type_into(editor, panel, scope, number(axis), text);
        };
        const auto show = [&](std::span<const std::string> guids) {
            select_all(editor, guids);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        };
        const auto rotation = [&](const std::string &guid) {
            return rotation_of(editor, guid, field == "pose" ? "pose.rotation" : field);
        };
        const auto turned = [&](const std::string &guid, f32 x, f32 y) {
            return turned_to(rotation(guid), x, y);
        };
        SUBCASE("typed while it was the only one") {
            bool last = false;
            // Each kind in both orders, one inside the other: groups that follow each other do not multiply.
            SUBCASE("a rotation") {
                SUBCASE("beside the last selected") {}
                SUBCASE("as the last selected") {
                    last = true;
                }
            }
            SUBCASE("the rotation of a transform inside a component") {
                field = "pose";
                first = 3;
                SUBCASE("beside the last selected") {}
                SUBCASE("as the last selected") {
                    last = true;
                }
            }
            std::vector<std::string> gauges = make(0.0f, 40.0f);
            const std::string alone = gauges[0];
            const std::string other = gauges[1];
            if (last) {
                std::swap(gauges[0], gauges[1]);
            }
            show(std::span(&alone, 1));
            type(1, "120");
            show(gauges);
            type(1, "— - 5");
            CHECK(turned(alone, 0.0f, 115.0f));
            CHECK(turned(other, 0.0f, 35.0f));
        }
        SUBCASE("a drag of another axis") {
            const std::vector<std::string> gauges = make(0.0f, 0.0f);
            show(std::span(gauges).first(1));
            type(1, "120");
            show(gauges);
            drag_number(editor, panel, scope, number_in(GAUGE, "/facing", 0));
            const math::quat last = rotation(gauges[1]);
            const f32 x = glm::degrees(2.0f * std::atan2(last.x, last.w));
            REQUIRE(x > 1.0f);
            CHECK(turned(gauges[1], x, 0.0f));
            CHECK(turned(gauges[0], x, 120.0f));
        }
        SUBCASE("unless it is turned exactly as the last selected one, which then stays its equal") {
            const std::vector<std::string> gauges = make(0.0f, 0.0f);
            show(std::span(gauges).first(1));
            type(1, "120");
            // As a duplicate of the first: the same rotation, whose own row would read 180, 60, 180.
            set_gauge(editor, gauges[1], field, value_of(editor, gauges[0], gauge_path(field)));
            show(gauges);
            CHECK(edit_start(editor, panel, scope, number(1)) == "60");
            SUBCASE("a drag") {
                drag_number(editor, panel, scope, number_in(GAUGE, "/facing", 0));
                CHECK_FALSE(turned(gauges[1], 0.0f, 120.0f));
            }
            SUBCASE("a number typed") {
                type(1, "70");
                CHECK(turned(gauges[1], 0.0f, 110.0f));
            }
            CHECK(math::same_rotation(rotation(gauges[0]), rotation(gauges[1]), 1.0e-5f));
        }
        SUBCASE("and its equal's angles count for the dash of a third") {
            const std::vector<std::string> gauges = make_gauges(editor, field, std::vector<std::string>{
              rotation_text(0.0f, 0.0f, 0.0f), rotation_text(0.0f, 150.0f, 0.0f), rotation_text(0.0f, 0.0f, 0.0f),
            });
            show(std::span(gauges).first(1));
            type(1, "120");
            set_gauge(editor, gauges[2], field, value_of(editor, gauges[0], gauge_path(field)));
            show(gauges);
            // On screen the first and the last are 180, 60, 180, and the one between them is 180, 30, 180.
            CHECK(edit_start(editor, panel, scope, number(0)) == "180");
            CHECK(edit_start(editor, panel, scope, number(1)) == "—");
            CHECK(edit_start(editor, panel, scope, number(2)) == "180");
        }
        SUBCASE("while the row shows a quaternion, as a row of its own does") {
            const std::vector<std::string> gauges = make_gauges(editor, field, std::vector<std::string>{
              rotation_text(0.0f, 0.0f, 0.0f), rotation_text(20.0f, 0.0f, 0.0f),
            });
            show(gauges);
            type(1, "120");
            show_as(editor, panel, scope, "/facing", "quaternion");
            type(2, "0.5");
            REQUIRE_FALSE(turned(gauges[0], 0.0f, 120.0f));
            (void) editor.ok("history.undo");
            draw(editor, panel, scope);
            REQUIRE(turned(gauges[0], 0.0f, 120.0f));
            show_as(editor, panel, scope, "/facing", "angles");
            type(1, "— - 5");
            CHECK(turned(gauges[0], 0.0f, 115.0f));
            CHECK(turned(gauges[1], 20.0f, 115.0f));
        }
        SUBCASE("only the angles that differ start from the dash") {
            const std::vector<std::string> gauges = make(30.0f, 60.0f);
            show(gauges);
            type(1, "— * 2");
            CHECK(turned(gauges[0], 0.0f, 60.0f));
            CHECK(turned(gauges[1], 0.0f, 120.0f));
            CHECK(edit_start(editor, panel, scope, number(0)) == "0");
            CHECK(edit_start(editor, panel, scope, number(1)) == "—");
            CHECK(edit_start(editor, panel, scope, number(2)) == "0");
        }
        SUBCASE("until its rotation changes elsewhere, as a row of its own forgets them") {
            f32 x = 0.0f;
            SUBCASE("beside its equal") {}
            SUBCASE("beside another rotation") {
                x = 20.0f;
            }
            const std::vector<std::string> gauges = make_gauges(editor, field, std::vector<std::string>{
              rotation_text(0.0f, 0.0f, 0.0f), rotation_text(x, 40.0f, 0.0f),
            });
            show(gauges);
            type(1, "120");
            (void) editor.ok("history.undo");
            draw(editor, panel, scope);
            (void) editor.ok("history.redo");
            draw(editor, panel, scope);
            // Read from the rotation, 120 is 180, 60, 180: the row shows 60.
            CHECK(edit_start(editor, panel, scope, number(1)) == "60");
            type(1, "— - 5");
            CHECK(turned(gauges[0], 0.0f, 125.0f));
            CHECK(turned(gauges[1], x, 125.0f));
        }
        SUBCASE("as the row shows them for the last selected, whatever Play does in between") {
            const std::vector<std::string> gauges = make(0.0f, 40.0f);
            (void) editor.ok("play.start");
            show(gauges);
            type(1, "120");
            const ecs::entity last = editor.scene().find_guid(uuid_of(gauges[1]));
            auto *played = editor.scene().world().get<inspector_test::gauge>(last);
            REQUIRE(played != nullptr);
            const math::quat typed = played->facing;
            // Away and back, without a command: the row reads the angles anew.
            for (const math::quat &facing : {math::quat(1.0f, 0.0f, 0.0f, 0.0f), typed}) {
                played->facing = facing;
                draw(editor, panel, scope);
            }
            CHECK(edit_start(editor, panel, scope, number(1)) == "60");
            // The other one is turned exactly as the last selected one, so it counts with the 60 on screen too.
            type(1, "— - 5");
            CHECK(turned(gauges[0], 0.0f, 125.0f));
            CHECK(turned(gauges[1], 0.0f, 125.0f));
        }
    }

    TEST_CASE("inspector_panel - each selected object keeps the hue its row showed for a grey") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "hsva"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const std::vector<std::string> greys = {"[0.5,0.5,0.5,1]", "[0.75,0.75,0.75,1]"};
        std::vector<std::string> gauges = make_gauges(editor, "colour", greys);
        const std::string green = gauges[0];
        const std::string other = gauges[1];
        const auto number = [&](usize channel) {
            return number_in(GAUGE, "/colour", channel).id;
        };
        const auto type = [&](usize channel, const char *text) {
            type_into(editor, panel, scope, number(channel), text);
        };
        const auto show = [&](std::span<const std::string> guids) {
            select_all(editor, guids);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        };
        const auto check = [&](const std::string &guid, const math::vec3 &expected) {
            check_colour(editor, guid, "colour", expected);
        };
        SUBCASE("typed while it was the only one") {
            SUBCASE("beside the last selected") {}
            SUBCASE("as the last selected") {
                std::swap(gauges[0], gauges[1]);
            }
            show(std::span(&green, 1));
            type(0, "120");
            show(gauges);
            CHECK(edit_start(editor, panel, scope, number(0)) == "—");
            type(1, "50");
            check(green, math::vec3(0.25f, 0.5f, 0.25f));
            check(other, math::vec3(0.75f, 0.375f, 0.375f));
        }
        SUBCASE("one hue typed for all is no difference any more") {
            show(std::span(&green, 1));
            type(0, "120");
            show(gauges);
            CHECK(edit_start(editor, panel, scope, number(0)) == "—");
            type(0, "180");
            CHECK(edit_start(editor, panel, scope, number(0)) != "—");
        }
        SUBCASE("until it has another colour") {
            show(gauges);
            type(0, "120");
            const auto paint = [&](const char *colour) {
                set_gauge(editor, green, "colour", core::json::document::parse(colour).value());
                draw(editor, panel, scope);
            };
            paint("[0,0,1,1]");
            paint("[0.5,0.5,0.5,1]");
            type(1, "50");
            check(green, math::vec3(0.25f, 0.25f, 0.5f));
            check(other, math::vec3(0.375f, 0.75f, 0.375f));
        }
        SUBCASE("and goes on alone with the one typed for all of them") {
            // The first one's own row shows green, and the other one was never shown alone.
            show(std::span(&green, 1));
            type(0, "120");
            show(gauges);
            type(0, "240");
            usize channel = 1;
            SUBCASE("a grey, whose value no hue changes") {}
            SUBCASE("a black") {
                type(1, "100");
                type(2, "0");
                channel = 2;
            }
            show(std::span(&green, 1));
            type(channel, "50");
            show(std::span(&other, 1));
            type(channel, "50");
            const bool black = channel == 2;
            check(green, black ? math::vec3(0.0f, 0.0f, 0.5f) : math::vec3(0.25f, 0.25f, 0.5f));
            check(other, black ? math::vec3(0.0f, 0.0f, 0.5f) : math::vec3(0.375f, 0.375f, 0.75f));
        }
        SUBCASE("also where hues are shown only once the objects are selected") {
            (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba"}}));
            const std::vector<std::string> blues = make_gauges(editor, "colour", std::vector<std::string>{
              "[0,0,1,1]", "[0,0,1,1]",
            });
            show(blues);
            show_as(editor, panel, scope, "/colour", "hsva");
            open_field_menu(editor, panel, scope, GAUGE, kit::widget_kind::PROPERTY_ROW, "/colour");
            click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
            draw(editor, panel, scope);
            for (const std::string &guid : blues) {
                check(guid, math::vec3(1.0f, 1.0f, 1.0f));
            }
            type(1, "100");
            for (const std::string &guid : blues) {
                check(guid, math::vec3(0.0f, 0.0f, 1.0f));
            }
        }
        SUBCASE("as the row shows it for the last selected, whatever Play does in between") {
            (void) editor.ok("play.start");
            show(gauges);
            type(0, "120");
            const ecs::entity last = editor.scene().find_guid(uuid_of(other));
            auto *played = editor.scene().world().get<inspector_test::gauge>(last);
            REQUIRE(played != nullptr);
            // Blue and back, without a command: the row keeps the blue's hue.
            const math::vec4 grey = played->colour;
            for (const math::vec4 &colour : {math::vec4(0.0f, 0.0f, 1.0f, 1.0f), grey}) {
                played->colour = colour;
                draw(editor, panel, scope);
            }
            type(1, "50");
            check(green, math::vec3(0.25f, 0.5f, 0.25f));
            check(other, math::vec3(0.375f, 0.375f, 0.75f));
        }
    }

    TEST_CASE("inspector_panel - typed angles and a grey's hue are kept in nested structs and list elements too") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "hsva"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        std::string path = "part";
        std::string pointer = "/part";
        SUBCASE("a nested struct") {}
        SUBCASE("a list element") {
            path = "parts[1]";
            pointer = "/parts/1";
        }
        const auto field = [&](std::string_view name) {
            return std::format("{}.{}", path, name);
        };
        const auto type = [&](std::string_view name, usize number, const char *text) {
            const std::string row = std::format("{}/{}", pointer, name);
            type_into(editor, panel, scope, number_in(GAUGE, row, number).id, text);
        };
        const std::vector<std::string> gauges = make_gauges(editor, field("colour"), std::vector<std::string>{
          "[0.5,0.5,0.5]", "[0.5,0.5,0.5]",
        });
        const std::string &other = gauges[0];
        const std::string &last = gauges[1];
        select(editor, last);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // A list starts closed, and stays open for the next selection.
        const kit::record_item *list = in_section(GAUGE, kit::widget_kind::PROPERTY_GROUP, "/parts");
        REQUIRE(list != nullptr);
        activate(editor, panel, scope, list->id);
        type("facing", 1, "120");
        type("pose", 4, "120");
        type("colour", 0, "120");
        // Lists that differ show no elements, so the other one takes the same values.
        for (const std::string &turned : {field("facing"), field("pose.rotation")}) {
            set_gauge(editor, other, turned, value_of(editor, last, gauge_path(turned)));
        }
        select_all(editor, gauges);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        type("facing", 1, "— - 5");
        type("pose", 4, "— - 5");
        for (const std::string &guid : gauges) {
            CHECK(turned_to(rotation_of(editor, guid, field("facing")), 0.0f, 115.0f));
            CHECK(turned_to(rotation_of(editor, guid, field("pose.rotation")), 0.0f, 115.0f));
        }
        type("colour", 1, "50");
        check_colour(editor, last, field("colour"), math::vec3(0.25f, 0.5f, 0.25f));
        check_colour(editor, other, field("colour"), math::vec3(0.5f, 0.25f, 0.25f));
    }

    TEST_CASE("inspector_panel - a locked scale keeps its proportions when one number is typed (#553)") {
        editor_test::headless_editor editor = {};
        const std::vector<std::string> cells = {editor.create_entity("First"), editor.create_entity("Second")};
        const auto set = [&](usize cell, const std::array<f32, 3> &scale) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", cells[cell]}, {"scale", core::json::array({scale[0], scale[1], scale[2]})},
            }));
        };
        const auto scale_of = [&](usize cell) {
            const core::json::document value = value_of(editor, cells[cell], "transform.scale");
            return std::array<f32, 3>{
              value.root()[0].as_f32(), value.root()[1].as_f32(), value.root()[2].as_f32(),
            };
        };
        using numbers = std::array<f32, 3>;
        set(0, {2.0f, 3.0f, 1.0f});
        set(1, {1.0f, 0.0f, 4.0f});
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto lock = [&]() -> const kit::record_item & {
            const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(TRANSFORM, "/scale"));
            return CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::TOGGLE, row.bounds));
        };
        const auto type = [&](std::string_view row, usize axis, const char *text) {
            type_into(editor, panel, scope, number_in(TRANSFORM, row, axis).id, text);
        };
        const undo_stack &undo = editor.context().undo();
        SUBCASE("for one object, as one undo step") {
            select(editor, cells[0]);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            // Off at first, and only the Scale row has one, beside its first number.
            // Clear of the line between the columns: 10 pixels and the 15 of its tag lie before the first number.
            CHECK(lock().bounds.max.x <= number_in(TRANSFORM, "/scale", 0).bounds.min.x - 26.0f);
            CHECK(inside(kit::widget_kind::TOGGLE, row_in(TRANSFORM, "/position")->bounds) == nullptr);
            type("/scale", 0, "4");
            CHECK(scale_of(0) == numbers{4.0f, 3.0f, 1.0f});
            (void) editor.ok("history.undo");
            draw(editor, panel, scope);
            editor.context().set_keeps_column_widths(true);
            activate(editor, panel, scope, lock().id);
            CHECK(editor.context().user_settings().scaleLock);
            CHECK(load_user_settings(editor.user_config_directory()).settings.scaleLock);
            draw(editor, panel, scope);
            const usize entries = undo.cursor();
            type("/scale", 0, "4");
            CHECK(scale_of(0) == numbers{4.0f, 6.0f, 2.0f});
            CHECK(undo.cursor() == entries + 1);
            type("/scale", 1, "/ 4");
            CHECK(scale_of(0) == numbers{4.0f, 6.0f, 2.0f});
            type("/scale", 1, "1.5");
            CHECK(scale_of(0) == numbers{1.0f, 1.5f, 0.5f});
            type("/position", 0, "4");
            CHECK(position_of(editor, cells[0]).root()[1].as_f32() == 0.0f);
            activate(editor, panel, scope, lock().id);
            CHECK_FALSE(editor.context().user_settings().scaleLock);
            CHECK_FALSE(load_user_settings(editor.user_config_directory()).settings.scaleLock);
        }
        SUBCASE("for several objects, each with its own") {
            editor.context().user_settings().scaleLock = true;
            select_all(editor, cells);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const usize entries = undo.size();
            type("/scale", 0, "— * 2");
            CHECK(scale_of(0) == numbers{4.0f, 6.0f, 2.0f});
            CHECK(scale_of(1) == numbers{2.0f, 0.0f, 8.0f});
            CHECK(undo.size() == entries + 1);
            type("/scale", 0, "1");
            CHECK(scale_of(0) == numbers{1.0f, 1.5f, 0.5f});
            CHECK(scale_of(1) == numbers{1.0f, 0.0f, 4.0f});
            // A number that was 0 has no proportion to the others.
            type("/scale", 1, "3");
            CHECK(scale_of(0) == numbers{2.0f, 3.0f, 1.0f});
            CHECK(scale_of(1) == numbers{1.0f, 3.0f, 4.0f});
        }
    }

    TEST_CASE("inspector_panel - dragging one number of a locked scale counts from where the drag began (#553)") {
        editor_test::headless_editor editor = {};
        const std::vector<std::string> cells = {editor.create_entity("First"), editor.create_entity("Second")};
        for (const std::string &cell : cells) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", cell}, {"scale", core::json::array({2.0f, 3.0f, cell == cells[0] ? 1.0f : 5.0f})},
            }));
        }
        bool both = false;
        SUBCASE("one object") {
        }
        SUBCASE("two objects") {
            both = true;
        }
        select_all(editor, both ? cells : std::vector<std::string>{cells[0]});
        editor.context().user_settings().scaleLock = true;
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto scale_of = [&](usize cell) {
            const core::json::document value = value_of(editor, cells[cell], "transform.scale");
            return math::vec3(value.root()[0].as_f32(), value.root()[1].as_f32(), value.root()[2].as_f32());
        };
        const usize entries = editor.context().undo().size();
        ImGuiIO &io = ImGui::GetIO();
        const math::vec2 from = centre_of(number_in(TRANSFORM, "/scale", 0));
        io.AddMousePosEvent(from.x, from.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        // Down through 0 and up again: a scale of 0 must not be where it ends.
        bool wasBelow = false;
        for (f32 moved = 0.0f; moved >= -400.0f; moved -= 20.0f) {
            io.AddMousePosEvent(from.x + moved, from.y);
            draw(editor, panel, scope);
            wasBelow = wasBelow || scale_of(0).x < 0.0f;
        }
        CHECK((wasBelow || both));
        for (f32 moved = -400.0f; moved <= 60.0f; moved += 20.0f) {
            io.AddMousePosEvent(from.x + moved, from.y);
            draw(editor, panel, scope);
        }
        if (!both) {
            const math::vec3 held = scale_of(0);
            CHECK(held.y == doctest::Approx(1.5f * held.x));
            // The pointer rests while Alt goes down and up.
            io.AddKeyEvent(ImGuiMod_Alt, true);
            draw(editor, panel, scope);
            CHECK(scale_of(0) == math::vec3(held.x, 3.0f, 1.0f));
            io.AddKeyEvent(ImGuiMod_Alt, false);
            draw(editor, panel, scope);
            CHECK(scale_of(0) == held);
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        for (usize cell = 0; cell < (both ? 2u : 1u); ++cell) {
            CAPTURE(cell);
            const math::vec3 scale = scale_of(cell);
            CHECK(scale.x > 2.0f);
            CHECK(scale.y == doctest::Approx(1.5f * scale.x));
            CHECK(scale.z == doctest::Approx((cell == 0 ? 0.5f : 2.5f) * scale.x));
        }
        CHECK(editor.context().undo().size() == entries + 1);
    }

    TEST_CASE("inspector_panel - Alt never brings the drag of one object's scale to the next one (#553)") {
        editor_test::headless_editor editor = {};
        const std::string dragged = editor.create_entity("Dragged");
        const std::string next = editor.create_entity("Next");
        for (const auto &[guid, size] : {std::pair(dragged, 2.0f), std::pair(next, 7.0f)}) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"scale", core::json::array({size, 1.0f, 1.0f})},
            }));
        }
        select(editor, dragged);
        editor.context().user_settings().scaleLock = true;
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        ImGuiIO &io = ImGui::GetIO();
        const math::vec2 from = centre_of(number_in(TRANSFORM, "/scale", 0));
        io.AddMousePosEvent(from.x, from.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        io.AddMousePosEvent(from.x + 40.0f, from.y);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(value_of(editor, dragged, "transform.scale").root()[1].as_f32() > 1.0f);
        select(editor, next);
        draw(editor, panel, scope);
        const auto before = value_of(editor, next, "transform.scale");
        for (const bool held : {true, false}) {
            io.AddKeyEvent(ImGuiMod_Alt, held);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            CHECK(same_json_value(value_of(editor, next, "transform.scale").root(), before.root()));
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        CHECK(same_json_value(value_of(editor, next, "transform.scale").root(), before.root()));
    }

    TEST_CASE("inspector_panel - a drag inside a transform of several objects moves that number alone, in one step") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const std::vector<std::string> gauges = make_gauges(editor, "pose", std::vector<std::string>{
          pose_text("[1,2,3]", rotation_text(0.0f, 30.0f, 0.0f)),
          pose_text("[10,20,30]", rotation_text(0.0f, 50.0f, 0.0f)),
        });
        select_all(editor, gauges);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto pose = [&](usize gauge) {
            return value_of(editor, gauges[gauge], gauge_path("pose"));
        };
        const std::array<core::json::document, 2> before = {pose(0), pose(1)};
        const usize entries = editor.context().undo().size();
        drag_number(editor, panel, scope, number_in(GAUGE, "/pose", 0));
        CHECK(editor.context().undo().size() == entries + 1);
        const core::json::document dragged = pose(1);
        const core::json::value moved = dragged.root()["position"][0];
        CHECK(moved.as_f32() > 10.0f);
        for (usize index = 0; index < gauges.size(); ++index) {
            CAPTURE(index);
            core::json::document expected = core::json::document::from_value(before[index].root());
            REQUIRE(expected.set_pointer("/position/0", moved));
            CHECK(same_json_value(pose(index).root(), expected.root()));
        }
    }

    TEST_CASE("inspector_panel - a sum typed in the picker of several colours counts with each one's own channel") {
        editor_test::headless_editor editor = {};
        register_gauge(editor);
        const std::vector<std::string> values = {"[0.5,0.25,0.75,1]", "[0.25,0.5,0.125,1]"};
        const std::vector<std::string> gauges = make_gauges(editor, "colour", values);
        select_all(editor, gauges);
        // The picker's channels are red, green and blue, whatever the row shows.
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba255"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(GAUGE, "/colour"));
        const auto &swatch = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::COLOUR_SWATCH, row.bounds));
        activate(editor, panel, scope, swatch.id);
        draw(editor, panel, scope);
        // Rows may lie under the picker: its red is the first number drawn after its channels began.
        const std::span<const kit::record_item> items = record().items();
        const auto channels = std::ranges::find_if(items, [](const kit::record_item &item) {
            return record().key_of(item) == "channels";
        });
        const auto red = std::ranges::find_if(channels, items.end(), [](const kit::record_item &item) {
            return item.kind == kit::widget_kind::NUMBER_FIELD;
        });
        REQUIRE(red != items.end());
        const usize entries = editor.context().undo().size();
        type_into(editor, panel, scope, red->id, "— / 2");
        const auto holds = [&](const std::string &guid, std::string_view colour) {
            const core::json::document expected = core::json::document::parse(colour).value();
            return same_json_value(value_of(editor, guid, gauge_path("colour")).root(), expected.root());
        };
        CHECK(holds(gauges[0], "[0.25,0.25,0.75,1]"));
        CHECK(holds(gauges[1], "[0.125,0.5,0.125,1]"));
        CHECK(editor.context().undo().size() == entries + 1);
    }

    TEST_CASE("inspector_panel - #423 a module's drawer that reports its drag leaves one undo step") {
        editor_test::headless_editor editor = {};
        CONJURE_REQUIRE_OK(editor.context().modules()->load(editor_test::add_ui_plugin(editor)));
        const std::string guid = select_lamp(editor);
        property_drawer_registry drawers = {};
        drawers.set_module_drawers(&editor.context().module_consumer());
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        REQUIRE(probe.drawerDraws > 0);
        const auto tension = [&] {
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", LAMP}}));
            return got.root()["value"]["path"]["tension"].as_f64();
        };
        const usize entries = editor.context().undo().size();
        // Two drags of three frames each.
        probe.drawerEdits = true;
        for (const f64 first : {0.625, 0.125}) {
            for (int frame = 0; frame < 3; ++frame) {
                probe.drawerDrag = frame == 0;
                probe.drawerTension = first + 0.0625 * frame;
                draw(editor, panel, scope);
            }
        }
        probe.drawerEdits = false;
        CHECK(tension() == 0.25);
        CHECK(editor.context().undo().size() == entries + 2);
        (void) editor.ok("history.undo");
        CHECK(tension() == 0.75);
        (void) editor.ok("history.undo");
        CHECK(tension() == 0.5);
    }

    TEST_CASE("inspector_panel - #445 a Mesh Renderer colour drag undoes and redoes as one edit") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
        const std::string guid = editor.create_entity("Door");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", MESH}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto colour = [&] {
            const auto got = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", MESH}}));
            return core::json::to_string(got.root()["value"]["colour"]);
        };
        const std::string white = colour();
        const usize entries = editor.context().undo().size();
        const kit::record_item *row = row_in(MESH, "/colour");
        REQUIRE(row != nullptr);
        const kit::record_item *swatch = inside(kit::widget_kind::COLOUR_SWATCH, row->bounds);
        REQUIRE(swatch != nullptr);
        activate(editor, panel, scope, swatch->id);
        draw(editor, panel, scope);
        const kit::record_item *area = record().find("area");
        REQUIRE(area != nullptr);
        drag_number(editor, panel, scope, *area);
        const std::string painted = colour();
        REQUIRE(painted != white);
        CHECK(editor.context().undo().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(colour() == white);
        (void) editor.ok("history.redo");
        CHECK(colour() == painted);
    }

    TEST_CASE("inspector_panel - #423 a drag in a colour's picker and the Escape after it are one undo step") {
        editor_test::headless_editor editor = {};
        const std::string guid = select_lamp(editor);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto red = [&] {
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", LAMP}}));
            return got.root()["value"]["colour"][0].as_f32();
        };
        const usize entries = editor.context().undo().size();
        const kit::record_item *row = row_in(LAMP, "/colour");
        REQUIRE(row != nullptr);
        const kit::record_item *swatch = inside(kit::widget_kind::COLOUR_SWATCH, row->bounds);
        REQUIRE(swatch != nullptr);
        activate(editor, panel, scope, swatch->id);
        draw(editor, panel, scope);
        const kit::record_item *area = record().find("area");
        REQUIRE(area != nullptr);
        REQUIRE(area->kind == kit::widget_kind::COLOUR_SLIDER);
        drag_number(editor, panel, scope, *area);
        REQUIRE(record().find("area") != nullptr);
        CHECK(red() != 0.25f);
        CHECK(editor.context().undo().size() == entries + 1);
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw(editor, panel, scope);
        CHECK(record().find("area") == nullptr);
        CHECK(red() == 0.25f);
        CHECK(editor.context().undo().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(red() == 0.25f);
    }

    TEST_CASE("regression - #423 a drag or a typed value is one undo step, the component's next edit another") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Edited");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto value_of = [&](std::string_view field) {
            const std::string path = "transform." + std::string(field);
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", path}}));
            return got.root()["value"][0].as_f32();
        };
        const auto drag = [&](std::string_view row, f32 offset = 0.0f) {
            drag_number(editor, panel, scope, number_in(TRANSFORM, row, 0), offset);
        };
        const auto type = [&](std::string_view row, const char *text) {
            type_into(editor, panel, scope, number_in(TRANSFORM, row, 0).id, text);
        };
        const undo_stack &undo = editor.context().undo();
        const usize entries = undo.size();
        f32 first = 0.0f;

        SUBCASE("two fields dragged") {
            drag("/position");
            first = value_of("position");
            drag("/scale");
            CHECK(value_of("scale") != 1.0f);
            CHECK(undo.size() == entries + 2);
            (void) editor.ok("history.undo");
            CHECK(value_of("scale") == 1.0f);
        }
        SUBCASE("one field dragged twice") {
            drag("/position");
            first = value_of("position");
            drag("/position", 12.0f);
            CHECK(value_of("position") != first);
            CHECK(undo.size() == entries + 2);
            (void) editor.ok("history.undo");
        }
        SUBCASE("two values typed") {
            type("/position", "4");
            first = 4.0f;
            type("/scale", "3");
            CHECK(value_of("scale") == 3.0f);
            CHECK(undo.size() == entries + 2);
            (void) editor.ok("history.undo");
            CHECK(value_of("scale") == 1.0f);
        }
        SUBCASE("dragged, then typed") {
            drag("/position");
            first = value_of("position");
            type("/position", "4");
            CHECK(undo.size() == entries + 2);
            (void) editor.ok("history.undo");
        }
        CHECK(first != 0.0f);
        CHECK(value_of("position") == first);
        (void) editor.ok("history.undo");
        CHECK(value_of("position") == 0.0f);
        CHECK(undo.size() == entries + 2);      // undone, and still there to redo
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #423 two fields of a script dragged one after the other are two undo steps") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Tuned", {"speed", "count"});
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.Tuned"},
            {"fields", core::json::object({{"speed", 1}, {"count", 2}})},
          })
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto field = [&](std::string_view name) {
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            return got.root()["value"]["scripts"][0]["fields"][name].as_i64();
        };
        const usize entries = editor.context().undo().size();
        drag_number(editor, panel, scope, number_in(SCRIPT_SECTION, "/scripts/0/fields/speed", 0));
        const i64 speed = field("speed");
        CHECK(speed != 1);
        drag_number(editor, panel, scope, number_in(SCRIPT_SECTION, "/scripts/0/fields/count", 0));
        CHECK(field("count") != 2);
        CHECK(editor.context().undo().size() == entries + 2);
        (void) editor.ok("history.undo");
        CHECK(field("count") == 2);
        CHECK(field("speed") == speed);
        (void) editor.ok("history.undo");
        CHECK(field("speed") == 1);
    }
#endif

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    struct listener_rig {
        static constexpr std::string_view SOURCE = "conjure.audio.audio_source";
        static constexpr std::string_view LISTENER = "conjure.audio.audio_listener";
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel{drawers};
        imgui_frame_scope scope{display()};
        editor_test::ui_kit uiKit;

        listener_rig() {
            draw(editor, panel, scope);
        }

        [[nodiscard]] std::string sound(std::string_view name, bool spatial = true) {
            const auto guid = editor.create_entity(name);
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", SOURCE}, {"value", core::json::object({{"spatial", spatial}})},
            }));
            select(editor, guid);
            return guid;
        }

        [[nodiscard]] std::string camera(std::string_view name, bool main, i32 priority) {
            const auto guid = editor.create_entity(name);
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", "camera"},
              {"value", core::json::object({{"isMain", main}, {"priority", priority}})},
            }));
            return guid;
        }

        [[nodiscard]] ecs::component_id listener() {
            return editor.context().components().find(core::string_id(LISTENER));
        }

        [[nodiscard]] const kit::record_item *offer() {
            draw(editor, panel, scope);
            return in_section(SOURCE, kit::widget_kind::BUTTON, "add_listener");
        }

        // The fixed test font wraps the explanation at this width. Check each complete paragraph, including
        // its colour, whatever the line breaks.
        [[nodiscard]] std::string paragraph(kit::colour_token colour) const {
            std::string text = {};
            bool inHint = false;
            for (const auto &item : record().items()) {
                if (record().key_of(item) == "listener_hint") {
                    inHint = true;
                } else if (inHint && record().key_of(item) == "add_listener") {
                    break;
                } else if (inHint && item.kind == kit::widget_kind::LABEL && item.text == colour) {
                    if (!text.empty()) {
                        text += ' ';
                    }
                    text += text_of(item);
                }
            }
            return text;
        }

        void press(u32 id) {
            activate(editor, panel, scope, id);
        }
    };

    TEST_CASE("inspector_panel - only spatial sources share one listener hint above Clip") {
        listener_rig rig;
        const auto music = rig.sound("Music", false);
        CHECK(rig.offer() == nullptr);
        const auto river = rig.sound("River");
        REQUIRE(rig.offer() != nullptr);
        CHECK(rig.paragraph(kit::colour_token::WARNING) == "No Audio Listener in this scene.");
        CHECK(rig.paragraph(kit::colour_token::BODY_TEXT) == "You hear the scene from the world's centre.");
        const auto &clip = CONJURE_REQUIRE_NOT_NULL(row_in(listener_rig::SOURCE, "/clip"));
        const auto &box = CONJURE_REQUIRE_NOT_NULL(record().find("listener_hint"));
        CHECK(box.bounds.max.y <= clip.bounds.min.y);
        (void) rig.editor.ok("selection.set", core::json::object({{"entities", core::json::array({music, river})}}));
        CHECK(rig.offer() == nullptr);
        (void) rig.editor.ok("component.set", core::json::object({
          {"entity", music}, {"path", "conjure.audio.audio_source.spatial"}, {"value", true},
        }));
        REQUIRE(rig.offer() != nullptr);
        CHECK(std::ranges::count_if(record().items(), [](const auto &item) {
            return record().key_of(item) == "add_listener";
        }) == 1);
    }

    TEST_CASE("inspector_panel - without a camera the hint cannot add a listener") {
        listener_rig rig;
        const auto sound = rig.sound("River");
        const auto steps = rig.editor.context().undo().size();
        const auto &button = CONJURE_REQUIRE_NOT_NULL(rig.offer());
        CHECK(button.has(kit::item_state_flags::DISABLED));
        rig.press(button.id);
        CHECK_FALSE(has_component(rig.editor, sound, listener_rig::LISTENER));
        CHECK(rig.editor.context().undo().size() == steps);
        CHECK(rig.editor.scene().roots().size() == 1);
    }

    TEST_CASE("inspector_panel - switching the listener or its ancestors updates the hint at the next draw") {
        listener_rig rig;
        const auto root = rig.editor.create_entity("Parent");
        const auto child = rig.editor.create_entity("Listener", root);
        auto &scene = rig.editor.scene();
        const auto parent = scene.find_guid(uuid_of(root));
        const auto target = scene.find_guid(uuid_of(child));
        (void) rig.sound("River");
        REQUIRE(rig.offer() != nullptr);
        auto &world = scene.world();
        const auto revision = rig.editor.context().revision();
        CONJURE_REQUIRE_OK(world.add_raw(target, rig.listener()));
        CHECK(rig.offer() == nullptr);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, rig.listener(), false));
        CHECK(rig.offer() != nullptr);
        CHECK(rig.paragraph(kit::colour_token::WARNING) == "No enabled Audio Listener in this scene.");
        CHECK(rig.paragraph(kit::colour_token::BODY_TEXT) == "You hear nothing until a listener is enabled.");
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, rig.listener(), true));
        CHECK(rig.offer() == nullptr);
        CONJURE_REQUIRE_OK(scene.set_enabled(target, false));
        CHECK(rig.offer() != nullptr);
        CONJURE_REQUIRE_OK(scene.set_enabled(target, true));
        CHECK(rig.offer() == nullptr);
        CONJURE_REQUIRE_OK(scene.set_enabled(parent, false));
        CHECK(rig.offer() != nullptr);
        CONJURE_REQUIRE_OK(scene.set_enabled(parent, true));
        CHECK(rig.offer() == nullptr);
        CONJURE_REQUIRE_OK(world.remove_raw(target, rig.listener()));
        CHECK(rig.offer() != nullptr);
        CHECK(rig.paragraph(kit::colour_token::WARNING) == "No Audio Listener in this scene.");
        CHECK(rig.editor.context().revision() == revision);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("inspector_panel - the listener offer survives idle frames and adds once to the game camera") {
        listener_rig rig;
        const auto other = rig.camera("Other", false, 20);
        const auto main = rig.camera("Player", true, 2);
        const auto first = rig.sound("River");
        const auto last = rig.sound("Rain");
        auto &editor = rig.editor;
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, last})}}));
        const auto steps = editor.context().undo().size();
        const auto &button = CONJURE_REQUIRE_NOT_NULL(rig.offer());
        CHECK(text_of(button) == "Add Listener to Main Camera");
        CHECK_FALSE(button.has(kit::item_state_flags::DISABLED));
        const auto id = button.id;
        // Each fresh search starts a new offer. Advancing the ECS clock alone cannot cancel a press.
        for (int frame = 0; frame < 5; ++frame) {
            editor.context().world().bump_version();
            const auto &same = CONJURE_REQUIRE_NOT_NULL(rig.offer());
            CHECK(same.id == id);
        }
        rig.press(id);
        CHECK(editor.context().selection().primary() == uuid_of(main));
        REQUIRE(has_component(editor, main, listener_rig::LISTENER));
        CHECK(value_of(editor, main, "conjure.audio.audio_listener.gain").root().as_f32() == 1.0f);
        for (const auto &untouched : {other, first, last}) {
            CHECK_FALSE(has_component(editor, untouched, listener_rig::LISTENER));
        }
        CHECK(editor.context().undo().size() == steps + 1);
        select(editor, first);
        CHECK(rig.offer() == nullptr);
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, main, listener_rig::LISTENER));
        CHECK(rig.offer() != nullptr);
        (void) editor.ok("history.redo");
        CHECK(has_component(editor, main, listener_rig::LISTENER));
        CHECK(rig.offer() == nullptr);
    }

    TEST_CASE("inspector_panel - the camera offer enables an existing listener without losing gain") {
        listener_rig rig;
        const auto camera = rig.camera("Camera", true, 1);
        (void) rig.editor.ok("component.add", core::json::object({
          {"entity", camera}, {"type", listener_rig::LISTENER}, {"enabled", false},
          {"value", core::json::object({{"gain", 0.5}})},
        }));
        const auto sound = rig.sound("River");
        const auto steps = rig.editor.context().undo().size();
        const auto &button = CONJURE_REQUIRE_NOT_NULL(rig.offer());
        CHECK(text_of(button) == "Enable Listener on Main Camera");
        rig.press(button.id);
        CHECK(rig.editor.context().undo().size() == steps + 1);
        select(rig.editor, sound);
        CHECK(rig.offer() == nullptr);
        CHECK(value_of(rig.editor, camera, "conjure.audio.audio_listener.gain").root().as_f32() == 0.5f);
        (void) rig.editor.ok("history.undo");
        CHECK(has_component(rig.editor, camera, listener_rig::LISTENER));
        CHECK(rig.offer() != nullptr);
    }

    TEST_CASE("inspector_panel - a listener press cannot move to a replacement camera") {
        listener_rig rig;
        const auto first = rig.camera("First", true, 2);
        const auto second = rig.camera("Second", true, 1);
        (void) rig.sound("River");
        const auto id = CONJURE_REQUIRE_NOT_NULL(rig.offer()).id;
        auto &scene = rig.editor.scene();
        CONJURE_REQUIRE_OK(scene.set_enabled(scene.find_guid(uuid_of(first)), false));
        rig.press(id);
        CHECK_FALSE(has_component(rig.editor, first, listener_rig::LISTENER));
        CHECK_FALSE(has_component(rig.editor, second, listener_rig::LISTENER));
        const auto next = CONJURE_REQUIRE_NOT_NULL(rig.offer()).id;
        CHECK(next != id);
        rig.press(next);
        CHECK(has_component(rig.editor, second, listener_rig::LISTENER));
    }

    TEST_CASE("inspector_panel - Play and Pause show the hint without changing the camera") {
        listener_rig rig;
        const auto camera = rig.camera("Camera", true, 1);
        (void) rig.sound("River");
        (void) rig.editor.ok("play.start");
        SUBCASE("playing") {}
        SUBCASE("paused") {
            (void) rig.editor.ok("play.pause");
        }
        const auto &button = CONJURE_REQUIRE_NOT_NULL(rig.offer());
        CHECK(button.has(kit::item_state_flags::DISABLED));
        rig.press(button.id);
        CHECK_FALSE(has_component(rig.editor, camera, listener_rig::LISTENER));
        (void) rig.editor.ok("play.stop");
        const auto &again = CONJURE_REQUIRE_NOT_NULL(rig.offer());
        CHECK_FALSE(again.has(kit::item_state_flags::DISABLED));
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - script listener changes reach a running scene without an editor edit") {
        listener_rig rig;
        const auto player = rig.editor.create_entity("Player");
        (void) rig.sound("River");
        (void) rig.editor.ok("play.start");
        auto &context = rig.editor.context();
        const auto &api = CONJURE_REQUIRE_NOT_NULL(context.scripting()).native_api();
        const auto handle = rig.editor.scene().find_guid(uuid_of(player)).to_u64();
        const u32 type = rig.listener().value;
        const auto revision = context.revision();
        REQUIRE(rig.offer() != nullptr);
        REQUIRE(api.component_add(handle, type, nullptr) == 1);
        CHECK(rig.offer() == nullptr);
        REQUIRE(api.component_set_enabled(handle, type, 0) == 1);
        CHECK(rig.offer() != nullptr);
        REQUIRE(api.component_set_enabled(handle, type, 1) == 1);
        CHECK(rig.offer() == nullptr);
        REQUIRE(api.component_remove(handle, type) == 1);
        CHECK(rig.offer() != nullptr);
        CHECK(context.revision() == revision);
        (void) rig.editor.ok("play.stop");
    }
#endif

    TEST_CASE("inspector_panel - a listener in a resident level counts until that level unloads") {
        listener_rig rig;
        auto &editor = rig.editor;
        const auto player = editor.create_entity("Player");
        (void) editor.ok("component.add", core::json::object({{"entity", player}, {"type", listener_rig::LISTENER}}));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/resident"}}));
        (void) editor.ok("scene.new", core::json::object({{"name", "River"}, {"path", "scenes/river.scene.json"}}));
        (void) rig.sound("River");
        (void) editor.ok("play.start");
        REQUIRE(rig.offer() != nullptr);
        auto &levels = editor.context().scene_manager();
        const auto resident = levels.load_file(
          editor.context().filesystem(), "assets://scenes/resident.scene.json", scene::load_mode::ADDITIVE
        );
        CONJURE_REQUIRE_OK(resident);
        CHECK(rig.offer() == nullptr);
        CONJURE_REQUIRE_OK(levels.unload(resident.value()));
        CHECK(rig.offer() != nullptr);
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("inspector_panel - #417 a sound dropped on Clip is one step of its own, a wrong asset changes nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets";
        (void) editor_test::write_silent_wav(folder / "steps.wav", 0.1);
        (void) editor_test::write_tiny_png(folder / "cell.png");
        const auto import = [&](std::string_view source) {
            const core::json::document done = editor.ok("asset.import", core::json::object({{"source", source}}));
            return std::string(done.root()["uuid"].as_string());
        };
        const std::string sound = import("steps.wav");
        const std::string picture = import("cell.png");
        constexpr std::string_view AUDIO = "conjure.audio.audio_source";
        const std::string guid = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", AUDIO}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        SUBCASE("asset names") {
            panel.set_advanced(false);
        }
        SUBCASE("Advanced, where the slot shows the UUID") {
            panel.set_advanced(true);
        }
        const auto field = [&](std::string_view name) {
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", AUDIO}}));
            return core::json::document::from_value(got.root()["value"][name]);
        };
        const auto drop = [&](std::string_view asset) {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *row = row_in(AUDIO, "/clip");
            REQUIRE(row != nullptr);
            const kit::record_item *slot = inside(kit::widget_kind::ASSET_SLOT, row->bounds);
            REQUIRE(slot != nullptr);
            const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
            editor_ui_test::drop_asset(editor, panel, scope, asset, slot->bounds.centre(), size);
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // The volume changed just before: the drop is no part of that step.
        const f64 before = field("volume").root().as_f64();
        drag_number(editor, panel, scope, number_in(AUDIO, "/volume", 0));
        const f64 volume = field("volume").root().as_f64();
        REQUIRE(volume != before);
        const usize steps = editor.context().undo().size();
        drop(picture);
        CHECK(field("clip").root().as_string() != picture);
        CHECK(editor.context().undo().size() == steps);
        drop(sound);
        CHECK(field("clip").root().as_string() == sound);
        CHECK(editor.context().undo().size() == steps + 1);
        // The keyboard came along: Del does not reach the file selected in Assets.
        const ImGuiWindow *keyboard = ImGui::GetCurrentContext()->NavWindow;
        REQUIRE(keyboard != nullptr);
        CHECK(std::string_view(keyboard->RootWindow->Name).find("Inspector") != std::string_view::npos);
        (void) editor.ok("history.undo");
        CHECK(field("clip").root().as_string() != sound);
        CHECK(field("volume").root().as_f64() == volume);
        // While the game runs it changes the running entity, and Stop takes it back.
        (void) editor.ok("play.start");
        drop(sound);
        CHECK(field("clip").root().as_string() == sound);
        (void) editor.ok("play.stop");
        CHECK(field("clip").root().as_string() != sound);
    }

    TEST_CASE("inspector_panel - #417 a slot whose asset is gone or was replaced warns and says to choose it again") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "steps.wav";
        (void) editor_test::write_silent_wav(file, 0.1);
        const core::json::document imported =
          editor.ok("asset.import", core::json::object({{"source", "steps.wav"}}));
        std::string sound = std::string(imported.root()["uuid"].as_string());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view AUDIO = "conjure.audio.audio_source";
        constexpr std::string_view HINT = "The file of this asset is gone or was replaced. Choose the asset again.";
        const std::string guid = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", AUDIO}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto slot_name = [&] {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *row = row_in(AUDIO, "/clip");
            REQUIRE(row != nullptr);
            const kit::record_item *name = inside(kit::widget_kind::TEXT_FIELD, row->bounds);
            REQUIRE(name != nullptr);
            return *name;
        };
        const auto says_so = [&] {
            const kit::record_item name = slot_name();
            const math::vec2 at = centre_of(name);
            ImGui::GetIO().AddMousePosEvent(at.x, at.y);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, panel, scope);
            }
            const std::span<const kit::record_item> items = record().items();
            const bool said = std::any_of(items.begin(), items.end(), [&](const kit::record_item &item) {
                return text_of(item) == HINT;
            });
            ImGui::GetIO().AddMousePosEvent(-1000.0f, -1000.0f);
            draw(editor, panel, scope);
            return said;
        };
        // An empty slot, then the asset with its file: no warning.
        CHECK(slot_name().text != kit::colour_token::WARNING);
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid},
          {"path", std::string(AUDIO) + ".clip"},
          {"value", sound},
        }));
        CHECK(slot_name().text != kit::colour_token::WARNING);
        CHECK_FALSE(says_so());
        std::error_code error = {};
        SUBCASE("replaced under a new uuid") {
            REQUIRE(std::filesystem::remove(assets::meta_path_of(file.generic_string()), error));
            CONJURE_REQUIRE_OK(database.scan());
            const std::optional<core::uuid> lost = core::uuid::parse(sound);
            REQUIRE(lost.has_value());
            REQUIRE(database.is_shadowed(*lost));
            CHECK(text_of(slot_name()).find("steps.wav") != std::string_view::npos);
        }
        SUBCASE("its file gone") {
            REQUIRE(std::filesystem::remove(file, error));
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(text_of(slot_name()).find("steps.wav") != std::string_view::npos);
        }
        SUBCASE("no record of it") {
            CONJURE_REQUIRE_OK(database.delete_asset(core::uuid::parse(sound).value_or(core::uuid::null())));
            CHECK(text_of(slot_name()).find(sound) != std::string_view::npos);
        }
        CHECK(slot_name().text == kit::colour_token::WARNING);
        CHECK(says_so());
        panel.set_advanced(true);
        CHECK(slot_name().text == kit::colour_token::WARNING);
    }

    TEST_CASE("inspector_panel - #417 a material lands in the element of Materials it is dropped on") {
        editor_test::headless_editor editor = {};
        const core::json::document made =
          editor.ok("asset.create_material", core::json::object({{"path", "stone"}}));
        const std::string material = std::string(made.root()["uuid"].as_string());
        constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
        const std::string guid = editor.create_entity("Rock");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", MESH}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *row = row_in(MESH, "/materials/1");
        if (row == nullptr) {
            // The list starts closed.
            const kit::record_item *group = in_section(MESH, kit::widget_kind::PROPERTY_GROUP, "/materials");
            REQUIRE(group != nullptr);
            activate(editor, panel, scope, group->id);
            row = row_in(MESH, "/materials/1");
        }
        REQUIRE(row != nullptr);
        const kit::record_item *slot = inside(kit::widget_kind::ASSET_SLOT, row->bounds);
        REQUIRE(slot != nullptr);
        const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
        editor_ui_test::drop_asset(editor, panel, scope, material, slot->bounds.centre(), size);
        const core::json::document got =
          editor.ok("component.get", core::json::object({{"entity", guid}, {"path", MESH}}));
        CHECK(got.root()["value"]["materials"][1].as_string() == material);
        CHECK(got.root()["value"]["materials"][0].as_string() != material);
    }

    TEST_CASE("asset_parts - #431 a model's meshes in the order of its file, without the pieces cut from one, a "
      "repeated name with a number") {
        const core::uuid model = core::uuid::generate();
        const core::uuid other = core::uuid::generate();
        constexpr assets::asset_type_id MESH = assets::make_asset_type_id("conjure.renderer.mesh");
        constexpr assets::asset_type_id MATERIAL = assets::make_asset_type_id("conjure.renderer.material");
        std::vector<assets::asset_record> records = {};
        const auto add = [&](const core::uuid &parent, std::string_view path, std::string_view name,
          assets::asset_type_id type) {
            assets::asset_record record = {};
            record.id = core::uuid::generate();
            record.parentId = parent;
            record.type = type;
            record.subPath = std::string(path);
            record.displayName = std::string(name);
            records.push_back(record);
            return record.id.to_string();
        };
        const std::string door = add(model, "mesh/10", "Door", MESH);
        const std::string wheel = add(model, "mesh/2", "Wheel", MESH);
        const std::string body = add(model, "mesh/1", "Wheel", MESH);
        (void) add(model, "mesh/1/part/1", "Wheel part 1", MESH);
        (void) add(model, "mesh/1/part/2", "Wheel part 2", MESH);
        (void) add(model, "material/0", "Paint", MATERIAL);
        (void) add(other, "mesh/0", "Tree", MESH);
        const std::vector<asset_part> parts = parts_of_asset(records, model, MESH);
        REQUIRE(parts.size() == 3);
        CHECK(parts[0].guid == body);
        CHECK(parts[0].name == "Wheel");
        CHECK(parts[1].guid == wheel);
        CHECK(parts[1].name == "Wheel (2)");
        CHECK(parts[2].guid == door);
        CHECK(parts[2].name == "Door");
        CHECK(parts_of_asset(records, core::uuid::generate(), MESH).empty());
    }

    TEST_CASE("inspector_panel - #431 a model dropped on Mesh fills it with its mesh or lists several") {
        // Models of one triangle: an embedded buffer of three u16 indices, then three positions.
        const auto model_of = [](std::string_view meshes) {
            constexpr std::string_view REST = R"(
  "buffers": [{
    "uri": "data:application/octet-stream;base64,AAABAAIAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAA=",
    "byteLength": 44
  }],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963},
    {"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}
  ]
})";
            return std::format(
              R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0]}}], )"
              R"("nodes": [{{"mesh": 0, "name": "root"}}], "meshes": [{}],{})",
              meshes,
              REST
            );
        };
        const auto mesh_of = [](std::string_view name) {
            return std::format(
              R"({{"name": "{}", "primitives": [{{"attributes": {{"POSITION": 1}}, "indices": 0}}]}})",
              name
            );
        };
        editor_test::headless_editor editor = {};
        const std::filesystem::path folder = editor.project_directory() / "assets";
        editor_test::write_file_with_folders(folder / "rock.gltf", model_of(mesh_of("Rock")));
        editor_test::write_file_with_folders(
          folder / "cart.gltf",
          model_of(mesh_of("Body") + ", " + mesh_of("Wheel"))
        );
        const auto import = [&](std::string_view source) {
            const core::json::document done = editor.ok("asset.import", core::json::object({{"source", source}}));
            return std::string(done.root()["uuid"].as_string());
        };
        const std::string rock = import("rock.gltf");
        const std::string cart = import("cart.gltf");
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto mesh_at = [&](std::string_view path) {
            const std::optional<assets::asset_id> id = database.find_by_path(path);
            REQUIRE_MESSAGE(id.has_value(), path);
            return id->to_string();
        };
        const std::string rockMesh = mesh_at("assets://rock.gltf#mesh/0");
        const std::string wheelMesh = mesh_at("assets://cart.gltf#mesh/1");
        constexpr std::string_view RENDERER = "conjure.renderer.mesh_renderer";
        const std::string guid = editor.create_entity("Thing");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", RENDERER}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        const auto mesh = [&] {
            const core::json::document got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", RENDERER}}));
            return std::string(got.root()["value"]["mesh"].as_string());
        };
        const auto drop = [&](std::string_view asset) {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *row = row_in(RENDERER, "/mesh");
            REQUIRE(row != nullptr);
            const kit::record_item *slot = inside(kit::widget_kind::ASSET_SLOT, row->bounds);
            REQUIRE(slot != nullptr);
            const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
            editor_ui_test::drop_asset(editor, panel, scope, asset, slot->bounds.centre(), size);
            draw(editor, panel, scope);
        };
        const auto listed = [&] {
            std::vector<kit::record_item> rows = {};
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::LIST_ROW) {
                    rows.push_back(item);
                }
            }
            return rows;
        };
        const std::string before = mesh();
        const usize steps = editor.context().undo().size();
        drop(rock);
        CHECK(mesh() == rockMesh);
        CHECK(listed().empty());
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(mesh() == before);
        (void) editor.ok("history.redo");
        drop(cart);
        CHECK(mesh() == rockMesh);
        REQUIRE(listed().size() == 2);
        CHECK(text_of(listed()[0]) == "Body");
        CHECK(text_of(listed()[1]) == "Wheel");
        close_menu(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(listed().empty());
        CHECK(mesh() == rockMesh);
        CHECK(editor.context().undo().size() == steps + 1);
        drop(cart);
        REQUIRE(listed().size() == 2);
        activate(editor, panel, scope, listed()[1].id);
        CHECK(mesh() == wheelMesh);
        CHECK(editor.context().undo().size() == steps + 2);
        (void) editor.ok("history.undo");
        CHECK(mesh() == rockMesh);
        // The model imported again with a mesh more: the list shows it.
        editor_test::write_file_with_folders(
          folder / "cart.gltf",
          model_of(mesh_of("Body") + ", " + mesh_of("Wheel") + ", " + mesh_of("Door"))
        );
        REQUIRE(import("cart.gltf") == cart);
        drop(cart);
        REQUIRE(listed().size() == 3);
        CHECK(text_of(listed()[2]) == "Door");
    }

    TEST_CASE("inspector_panel - #417 the read-only Prefab row takes no dropped prefab") {
        editor_test::headless_editor editor = {};
        const auto make = [&](std::string_view name) {
            const std::string root = editor.create_entity(name);
            const std::string path = std::format("prefabs/{}", name);
            (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", path}}));
            return root;
        };
        const auto prefab_of = [&](std::string_view root) {
            const core::json::document got = editor.ok(
              "component.get",
              core::json::object({{"entity", root}, {"path", "conjure.scene.prefab_instance"}})
            );
            return std::string(got.root()["value"]["prefab"].as_string());
        };
        const std::string cell = make("cell");
        const std::string other = make("other");
        const std::string own = prefab_of(cell);
        const std::string dragged = prefab_of(other);
        REQUIRE(own != dragged);
        select(editor, cell);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        panel.set_advanced(true);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *row = row_in(ENTITY_SECTION, "/prefab");
        REQUIRE(row != nullptr);
        const kit::record_item *slot = inside(kit::widget_kind::ASSET_SLOT, row->bounds);
        REQUIRE(slot != nullptr);
        const usize steps = editor.context().undo().size();
        const math::vec2 size(PANEL_SIZE.x, PANEL_SIZE.y);
        editor_ui_test::drop_asset(editor, panel, scope, dragged, slot->bounds.centre(), size);
        CHECK(prefab_of(cell) == own);
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("inspector_panel - a value's unfinished edit never writes into the entity selected next") {
        // The fields of one component are the same rows for every entity: their ids are the entity's own, so an edit
        // left open while another entity is selected does not end in the next one's component.
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *x = inside(kit::widget_kind::NUMBER_FIELD, row_in(TRANSFORM, "/position")->bounds);
        REQUIRE(x != nullptr);
        const u32 firstField = x->id;
        ImGui::ActivateItemByID(firstField);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        kit_test::type_text("9");
        draw(editor, panel, scope);
        select(editor, second);
        draw(editor, panel, scope);
        // The second's field is another widget: Enter there is no end of the first's edit.
        const kit::rect secondRow = row_in(TRANSFORM, "/position")->bounds;
        const kit::record_item *secondX = inside(kit::widget_kind::NUMBER_FIELD, secondRow);
        REQUIRE(secondX != nullptr);
        CHECK(secondX->id != firstField);
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw(editor, panel, scope);
        CHECK(position_of(editor, second).root()[0].as_f32() == doctest::Approx(0.0f));
        // The rows' open state is shared all the same: collapsed for one entity, collapsed for the next.
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        select(editor, first);
        draw(editor, panel, scope);
        CHECK(row_in(TRANSFORM, "/position") == nullptr);
        CHECK(position_of(editor, second).root()[0].as_f32() == doctest::Approx(0.0f));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - a script frames the selected target only while it can take the drop") {
        editor_test::headless_editor editor = {};
        const auto target = editor.create_entity("Player");
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        auto &context = editor.context();
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        select(editor, target);
        bool eligible = false;
        SUBCASE("selected in Edit") {
            eligible = true;
        }
        SUBCASE("nothing selected") {
            context.selection().clear();
        }
        SUBCASE("selected in Play") {
            (void) editor.ok("play.start");
        }
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        const auto before = context.undo().size();
        const auto inspect = [&](bool held) {
            const auto *window = content_window();
            const auto &bounds = window->InnerClipRect;
            const auto &ink = kit::require_kit().tokens().colour(kit::colour_token::DROP_LINE);
            bool left = false;
            bool right = false;
            for (const auto &vertex : kit_test::window_draw_list(window).VtxBuffer) {
                if (vertex.col == IM_COL32(ink.r, ink.g, ink.b, ink.a)) {
                    left = left || (vertex.pos.x < bounds.Min.x + 6.0f && vertex.pos.y < bounds.Min.y + 6.0f);
                    right = right || (vertex.pos.x > bounds.Max.x - 6.0f && vertex.pos.y > bounds.Max.y - 6.0f);
                }
            }
            CHECK(left == (held && eligible));
            CHECK(right == (held && eligible));
        };
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), {160, 200}, {800, 600}, inspect);
        CHECK(context.undo().size() == before + (eligible ? 1u : 0u));
    }

    TEST_CASE("inspector_panel - script release draws the properties and owns the tile above Clip") {
        editor_test::headless_editor editor = {};
        const auto target = editor.create_entity("Speaker");
        constexpr std::string_view AUDIO = "conjure.audio.audio_source";
        (void) editor.ok("component.add", core::json::object({{"entity", target}, {"type", AUDIO}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        select(editor, target);
        auto &context = editor.context();
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100.0f, PANEL_SIZE.y + 200.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(AUDIO, "/clip"));
        const auto *slot = inside(kit::widget_kind::ASSET_SLOT, row.bounds);
        REQUIRE(slot != nullptr);
        const auto before = context.undo().size();
        const auto audio = [&] {
            return editor.ok("component.get", core::json::object({{"entity", target}, {"path", AUDIO}}));
        };
        const auto original = audio();
        const auto inspect = [&](bool held) {
            CHECK(panel.components_drawn() > 0);
            CHECK(row_in(AUDIO, "/clip") != nullptr);
            CHECK(record().find(inspector_panel::ADD_COMPONENT_KEY) != nullptr);
            CHECK(kit::require_kit().drag_refusal().empty());
            CHECK(context.undo().size() == before + (held ? 0u : 1u));
        };
        const math::vec2 point = slot->bounds.centre();
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), point, {PANEL_SIZE.x, PANEL_SIZE.y}, inspect);
        CHECK(context.undo().size() == before + 1);
        CHECK(audio().root()["value"] == original.root()["value"]);
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.scripting());
        const auto entity = context.scene().find_guid(uuid_of(target));
        CHECK(runtime.has_script(entity, scripting::script_name_hash("Game.Flight")));
    }

    TEST_CASE("inspector_panel - a dropped script uses the selection and refuses a repeat or Play") {
        editor_test::headless_editor editor = {};
        const auto a = editor.create_entity("Runner");
        const auto b = editor.create_entity("Jumper");
        auto &context = editor.context();
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({a, b})}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        const auto drop = [&] {
            editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), math::vec2(160, 200));
        };
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.scripting());
        const auto has = [&](const std::string &target) {
            return runtime.has_script(
              context.scene().find_guid(uuid_of(target)), scripting::script_name_hash("Game.Flight")
            );
        };
        SUBCASE("one step and a reason if all have it") {
            const auto steps = context.undo().size();
            drop();
            CHECK(has(a));
            CHECK(has(b));
            CHECK(context.script_request() == nullptr);
            drop();
            CHECK(context.undo().size() == steps + 1);
            const auto &refusal = CONJURE_REQUIRE_NOT_NULL(context.script_request().get());
            CHECK(refusal.problem.find("already has the script 'Flight'") != std::string::npos);
            (void) editor.ok("history.undo");
            CHECK_FALSE(has(a));
            CHECK_FALSE(has(b));
        }
        SUBCASE("playing") {
            (void) editor.ok("play.start");
            const auto steps = context.undo().size();
            drop();
            CHECK_FALSE(has(a));
            CHECK_FALSE(has(b));
            CHECK(context.undo().size() == steps);
            CHECK(context.script_request() == nullptr);
        }
    }

    TEST_CASE("inspector_panel - Add Component lists project scripts and disables the attached class") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Player");
        (void) editor.ok("script.write", editor_test::script_write_args("Flight.cs",
          "namespace Game; class Flight : Conjure.ScriptBehaviour {} class Notes {}"));
        (void) editor.ok("script.create", core::json::object({{"name", "Spin"}}));
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Spin"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto before = editor.context().undo().size();
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY)).id);
        SUBCASE("the group shows the reason on the existing script") {
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(menu_item("Scripts")).id);
            const auto &flight = CONJURE_REQUIRE_NOT_NULL(menu_item("Game.Flight"));
            CHECK(text_of(flight) == "Flight");
            CHECK_FALSE(flight.has(kit::item_state_flags::DISABLED));
            CHECK(menu_item("Game.Notes") == nullptr);
            const auto &spin = CONJURE_REQUIRE_NOT_NULL(menu_item("Game.Spin"));
            REQUIRE(spin.has(kit::item_state_flags::DISABLED));
            scope.set_mouse(spin.bounds.centre(), false);
            for (int frame = 0; frame < 60; ++frame) {
                draw(editor, panel, scope);
            }
            CHECK(std::ranges::any_of(record().items(), [](const auto &item) {
                return text_of(item) == "'Player' already has the script 'Spin'.";
            }));
            CHECK(editor.context().undo().size() == before);
            activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(menu_item("Game.Flight")).id);
        }
        SUBCASE("search by class name and attach with Enter") {
            kit_test::type_text("flIG");
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            REQUIRE(menu_item("Game.Flight") != nullptr);
            CHECK(menu_item("Game.Spin") == nullptr);
            kit_test::key(ImGuiKey_Enter, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Enter, false);
            draw(editor, panel, scope);
        }
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity = editor.context().scene().find_guid(uuid_of(guid));
        CHECK(runtime.has_script(entity, scripting::script_name_hash("Game.Flight")));
        CHECK(editor.context().undo().size() == before + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(runtime.has_script(entity, scripting::script_name_hash("Game.Flight")));
        CHECK(runtime.has_script(entity, scripting::script_name_hash("Game.Spin")));
    }
#endif

    TEST_CASE("inspector_panel - Add Component offers ordinary tags and keeps the built-in switch separate") {
        editor_test::headless_editor editor = {};
        auto *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        ecs::dynamic_component_desc tag = {};
        tag.name = core::string_id::intern("Game.DisabledTrap");
        CONJURE_REQUIRE_OK(components->register_dynamic(tag));
        tag.name = core::string_id::intern("Game.DisabledHidden");
        tag.flags = ecs::component_flags::EDITOR_HIDDEN;
        CONJURE_REQUIRE_OK(components->register_dynamic(tag));
        const std::string guid = editor.create_entity("Trap");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &button = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY));
        activate(editor, panel, scope, button.id);
        kit_test::type_text("disabled");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(menu_item("conjure.scene.disabled") == nullptr);
        CHECK(menu_item("Game.DisabledHidden") == nullptr);
        const auto &choice = CONJURE_REQUIRE_NOT_NULL(menu_item("Game.DisabledTrap"));
        activate(editor, panel, scope, choice.id);
        CHECK(has_component(editor, guid, "Game.DisabledTrap"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, guid, "Game.DisabledTrap"));
        (void) editor.ok("history.redo");
        CHECK(has_component(editor, guid, "Game.DisabledTrap"));
    }

    TEST_CASE("inspector_panel - Add component lists the types the entity lacks, narrows them as typed, adds one") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *button = record().find(inspector_panel::ADD_COMPONENT_KEY);
        REQUIRE(button != nullptr);
        CHECK(text_of(*button) == "Add Component");
        CHECK(button->bounds.height() == doctest::Approx(28.0f));
        activate(editor, panel, scope, button->id);
        REQUIRE(menu_item("Rendering") != nullptr);
        CHECK(menu_item(SPRITE) == nullptr);
        CHECK(menu_item(TRANSFORM) == nullptr);
        // The filter has the keyboard: what is typed narrows the list at once, by title.
        const kit::record_item *filter = record().find("##filter");
        REQUIRE(filter != nullptr);
        CHECK(filter->kind == kit::widget_kind::SEARCH_FIELD);
        kit_test::type_text("spri");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(menu_item(SPRITE) != nullptr);
        CHECK(menu_item("conjure.renderer.camera") == nullptr);
        CHECK(text_of(*menu_item(SPRITE)) == "Sprite Rendering");
        activate(editor, panel, scope, menu_item(SPRITE)->id);
        CHECK(has_component(editor, guid, SPRITE));
        // A filter nothing matches says so. A registered name, which no row shows, matches nothing either.
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        kit_test::type_text("conjure.renderer");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        bool said = false;
        for (const kit::record_item &item : record().items()) {
            said = said || text_of(item) == "No component matches.";
        }
        CHECK(said);
    }

    TEST_CASE("inspector_panel - selecting another object closes Add Component") {
        editor_test::headless_editor editor = {};
        const auto [first, second] = create_pair(editor);
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY)).id);
        REQUIRE(menu_item("Rendering") != nullptr);
        select(editor, second);
        draw(editor, panel, scope);
        CHECK(menu_item("Rendering") == nullptr);
        CHECK(record().find("##filter") == nullptr);
    }

    TEST_CASE("inspector_panel - Add Component opens and closes groups and accepts a search with Enter") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Visual");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        const auto key = [&](ImGuiKey code) {
            kit_test::key(code, true);
            draw(editor, panel, scope);
            kit_test::key(code, false);
            draw(editor, panel, scope);
        };
        SUBCASE("search and submit from the keyboard") {
            kit_test::type_text("SpRiTe");
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            REQUIRE(menu_item(SPRITE) != nullptr);
            CHECK(text_of(*menu_item(SPRITE)) == "Sprite Rendering");
            CHECK(menu_item("Rendering") == nullptr);
            key(ImGuiKey_Enter);
            CHECK(has_component(editor, guid, SPRITE));
            CHECK(record().find("##filter") == nullptr);
            (void) editor.ok("history.undo");
            CHECK_FALSE(has_component(editor, guid, SPRITE));
        }
        SUBCASE("title prefixes beat substrings, which beat matching groups") {
            constexpr std::string_view RENDER = "conjure.renderer.render_settings";
            constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
            constexpr std::string_view CAMERA = "conjure.renderer.camera";
            kit_test::type_text("rENder");
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto &filter = CONJURE_REQUIRE_NOT_NULL(record().find("##filter"));
            scope.set_mouse(filter.bounds.centre(), false);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto &first = CONJURE_REQUIRE_NOT_NULL(menu_item(RENDER));
            const auto &second = CONJURE_REQUIRE_NOT_NULL(menu_item(MESH));
            const auto &third = CONJURE_REQUIRE_NOT_NULL(menu_item(CAMERA));
            CHECK(first.bounds.min.y < second.bounds.min.y);
            CHECK(second.bounds.min.y < third.bounds.min.y);
            CHECK(first.fill != kit::colour_token::CLEAR);
            key(ImGuiKey_Enter);
            CHECK(has_component(editor, guid, RENDER));
            CHECK_FALSE(has_component(editor, guid, CAMERA));
        }
        SUBCASE("Enter takes the highlighted result under the pointer") {
            constexpr std::string_view RENDER = "conjure.renderer.render_settings";
            constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
            kit_test::type_text("render");
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            // The pointer comes from the row above: a pointer that only appears has not moved, and a menu opened from
            // the keyboard follows the pointer once that moves.
            scope.set_mouse(CONJURE_REQUIRE_NOT_NULL(menu_item(RENDER)).bounds.centre(), false);
            draw(editor, panel, scope);
            scope.set_mouse(CONJURE_REQUIRE_NOT_NULL(menu_item(MESH)).bounds.centre(), false);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            CHECK(CONJURE_REQUIRE_NOT_NULL(menu_item(MESH)).has(kit::item_state_flags::HOVERED));
            CHECK(CONJURE_REQUIRE_NOT_NULL(menu_item(RENDER)).fill == kit::colour_token::CLEAR);
            key(ImGuiKey_Enter);
            CHECK(has_component(editor, guid, MESH));
            CHECK_FALSE(has_component(editor, guid, RENDER));
            (void) editor.ok("history.undo");
            CHECK_FALSE(has_component(editor, guid, MESH));
        }
        SUBCASE("Entity offers Tag and Layer without a second Transform") {
            click_menu_item(editor, panel, scope, "Entity");
            const auto &tag = CONJURE_REQUIRE_NOT_NULL(menu_item("conjure.scene.tag"));
            const auto &layer = CONJURE_REQUIRE_NOT_NULL(menu_item(LAYER));
            CHECK(text_of(tag) == "Tag");
            CHECK(text_of(layer) == "Layer");
            CHECK(menu_item(TRANSFORM) == nullptr);
        }
        SUBCASE("a group stays open for a choice") {
            click_menu_item(editor, panel, scope, "Rendering");
            REQUIRE(menu_item(SPRITE) != nullptr);
            CHECK(text_of(*menu_item(SPRITE)) == "Sprite");
            CHECK(menu_item(TRANSFORM) == nullptr);
            click_menu_item(editor, panel, scope, "Rendering");
            CHECK(menu_item(SPRITE) == nullptr);
            CHECK_FALSE(has_component(editor, guid, SPRITE));
        }
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        SUBCASE("Audio has short titles in order") {
            click_menu_item(editor, panel, scope, "Audio");
            const auto &listener = CONJURE_REQUIRE_NOT_NULL(menu_item("conjure.audio.audio_listener"));
            const auto &source = CONJURE_REQUIRE_NOT_NULL(menu_item("conjure.audio.audio_source"));
            CHECK(text_of(listener) == "Listener");
            CHECK(text_of(source) == "Source");
            CHECK(listener.bounds.min.y < source.bounds.min.y);
        }
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("Collider expands in place, with a short title for each shape") {
            click_menu_item(editor, panel, scope, "Collider");
            std::vector<std::string> labels = {};
            for (const auto &row : record().items()) {
                if (row.kind == kit::widget_kind::MENU_ITEM && row.role == kit::type_role::CONTROL) {
                    labels.emplace_back(text_of(row));
                }
            }
            CHECK(labels == std::vector<std::string>{"Box", "Capsule", "Convex", "Mesh", "Sphere"});
        }
        SUBCASE("matching a short title shows the group") {
            kit_test::type_text("box");
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto &box = CONJURE_REQUIRE_NOT_NULL(menu_item("conjure.physics.box_collider"));
            CHECK(text_of(box) == "Box Collider");
            CHECK(menu_item("conjure.physics.capsule_collider") == nullptr);
        }
#endif
    }

    TEST_CASE("inspector_panel - Add component's rows run in the order of their titles and show no type names") {
        editor_test::headless_editor editor = {};
        // Two types of a game that share one title: only their rows say which is which.
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        constexpr std::array<const char *, 2> SAME_TITLE = {"Arena.Health", "Town.Health"};
        for (const char *name : SAME_TITLE) {
            ecs::dynamic_component_desc desc = {};
            desc.name = core::string_id::intern(name);
            desc.size = sizeof(f32);
            desc.alignment = alignof(f32);
            desc.fields = HEALTH_FIELDS;
            CONJURE_REQUIRE_OK(components->register_dynamic(desc));
        }
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        // The bundled fonts: the rows' glyphs are drawn in their inks.
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        draw(editor, panel, scope);
        expand_component_groups(editor, panel, scope);
        std::vector<kit::record_item> rows = {};
        std::vector<std::string> groups = {};
        std::string group = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind != kit::widget_kind::MENU_ITEM) {
                continue;
            }
            if (item.role == kit::type_role::HEADING) {
                group = text_of(item);
            } else {
                REQUIRE_FALSE(group.empty());
                rows.push_back(item);
                groups.push_back(group);
            }
        }
        REQUIRE(rows.size() > 3);
        // Each row's text is its title alone; the two that share one add their registered name (the row's key). The
        // rows run in the order of the titles, the registered name breaking a tie.
        const auto shares_title = [&](const kit::record_item &row) {
            return record().key_of(row) == SAME_TITLE[0] || record().key_of(row) == SAME_TITLE[1];
        };
        const auto title_of = [&](const kit::record_item &row) {
            const std::string text(text_of(row));
            if (!shares_title(row)) {
                CHECK(text.find('.') == std::string::npos);
                CHECK(text.find('_') == std::string::npos);
                return text;
            }
            const std::string suffix = " " + std::string(record().key_of(row));
            REQUIRE(text.ends_with(suffix));
            return text.substr(0, text.size() - suffix.size());
        };
        REQUIRE(menu_item("conjure.renderer.render_settings") != nullptr);
        CHECK(text_of(*menu_item("conjure.renderer.render_settings")) == "Render settings");
        CHECK(std::ranges::is_sorted(groups));
        CHECK(menu_item(TRANSFORM) == nullptr);
        CHECK(text_of(*menu_item(SPRITE)) == "Sprite");
        CHECK(std::ranges::count_if(rows, shares_title) == 2);
        for (usize index = 1; index < rows.size(); ++index) {
            const std::string registered(record().key_of(rows[index]));
            const std::string before(record().key_of(rows[index - 1]));
            CAPTURE(registered);
            CAPTURE(before);
            const std::string title = title_of(rows[index]);
            const std::string titleBefore = title_of(rows[index - 1]);
            if (groups[index] == groups[index - 1]) {
                CHECK((titleBefore < title || (titleBefore == title && before < registered)));
            }
        }
        // The registered name where it stands is muted, never a faint hint (3.27 to 3.81:1 on the popup's fill). No
        // other row has any ink but its title's.
        REQUIRE(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        const ImGuiWindow *popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const theme_colour faint = tokens.colour(kit::colour_token::FAINT);
        const theme_colour muted = tokens.colour(kit::colour_token::MUTED);
        REQUIRE(faint != muted);
        const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
        const auto glyphs_in = [&](const theme_colour &colour, const kit::rect &area) {
            usize count = 0;
            for (const ImDrawVert &vertex : popup->DrawList->VtxBuffer) {
                const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
                  vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                const bool glyph = vertex.uv.x != white.x || vertex.uv.y != white.y;
                if (inside && glyph && vertex.col == IM_COL32(colour.r, colour.g, colour.b, colour.a)) {
                    ++count;
                }
            }
            return count;
        };
        for (const kit::record_item &row : rows) {
            CAPTURE(record().key_of(row));
            CHECK((glyphs_in(muted, row.bounds) > 0) == shares_title(row));
            CHECK(glyphs_in(faint, row.bounds) == 0);
        }
        kit::close_current_popup();

        // With one of the two on the entity, the other still says which it is.
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", SAME_TITLE[0]}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        draw(editor, panel, scope);
        click_menu_item(editor, panel, scope, "C# Components");
        CHECK(menu_item(SAME_TITLE[0]) == nullptr);
        REQUIRE(menu_item(SAME_TITLE[1]) != nullptr);
        CHECK(text_of(*menu_item(SAME_TITLE[1])) == "Health Town.Health");
        kit::close_current_popup();
    }

    /*-----------------------------------------------------------------------*/
    // The Persist panel's reveal (04b 3.16.11, phase 3)

    TEST_CASE("inspector_panel - reveal_pin opens a collapsed section, scrolls to the field and lights its row") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        for (const char *type : {"sprite", "camera"}) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}}));
        }
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        const ImVec2 shortPanel = ImVec2(340.0f, 260.0f);
        draw(editor, panel, scope, shortPanel);
        // The transform collapsed, and the view scrolled to its end.
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        ImGui::SetScrollY(const_cast<ImGuiWindow *>(content_window()), 100000.0f);
        draw(editor, panel, scope, shortPanel);
        draw(editor, panel, scope, shortPanel);
        REQUIRE(row_in(TRANSFORM, "/position") == nullptr);

        panel.reveal_pin(pins(editor)[0]);
        CHECK(panel.reveal().pending());
        CHECK(panel.reveal().section() == TRANSFORM);
        CHECK(panel.reveal().row() == "/position");
        draw(editor, panel, scope, shortPanel);
        draw(editor, panel, scope, shortPanel);
        const kit::record_item *position = row_in(TRANSFORM, "/position");
        REQUIRE(position != nullptr);
        CHECK_FALSE(panel.reveal().pending());
        CHECK(panel.reveal().highlighted() == position->id);
        // In view, inside the scrolled content.
        const ImGuiWindow *content = content_window();
        CHECK(position->bounds.min.y >= content->InnerClipRect.Min.y - 0.5f);
        CHECK(position->bounds.max.y <= content->InnerClipRect.Max.y + 0.5f);
        // Lit in the persist tone, behind the row: a persistSoft band reaching past it.
        const theme_colour band = uiKit.kit().tokens().colour(kit::colour_token::PERSIST_SOFT);
        CHECK(kit_test::count_vertices(*content->DrawList, band) > 0);
        // And the section stays open after.
        for (int frame = 0; frame < 120; ++frame) {
            draw(editor, panel, scope, shortPanel);
        }
        CHECK(row_in(TRANSFORM, "/position") != nullptr);
        CHECK(panel.reveal().strength(position->id, ImGui::GetTime()) == 0.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - reveal_pin of a part of a value, an agent's position.x, lights the value's row") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        for (const char *path : {"transform.position.x", "transform.position[2]"}) {
            CAPTURE(path);
            (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", path}}));
        }
        const ImVec2 shortPanel = ImVec2(340.0f, 260.0f);
        draw(editor, panel, scope, shortPanel);
        // The transform collapsed: the reveal opens it on its way.
        activate(editor, panel, scope, section_of(TRANSFORM)->id);
        draw(editor, panel, scope, shortPanel);
        REQUIRE(row_in(TRANSFORM, "/position") == nullptr);
        REQUIRE(pins(editor).size() == 2);
        for (const persist_entry &entry : pins(editor)) {
            CAPTURE(entry.pointer);
            REQUIRE(entry.pointer.starts_with("/position/"));
            panel.reveal_pin(entry);
            REQUIRE(panel.reveal().pending());
            draw(editor, panel, scope, shortPanel);
            draw(editor, panel, scope, shortPanel);
            const kit::record_item *position = row_in(TRANSFORM, "/position");
            REQUIRE(position != nullptr);
            CHECK_FALSE(panel.reveal().pending());
            CHECK(panel.reveal().highlighted() == position->id);
            const theme_colour band = uiKit.kit().tokens().colour(kit::colour_token::PERSIST_SOFT);
            CHECK(kit_test::count_vertices(*content_window()->DrawList, band) > 0);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - reveal_pin opens the groups on the way to a nested field") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        (void) editor.ok(
          "play.persist",
          core::json::object({{"entity", guid}, {"path", "test.inspector_mixer.stages[1].high"}})
        );
        draw(editor, panel, scope);
        // The list draws closed.
        REQUIRE(in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages") != nullptr);
        REQUIRE(row_in(MIXER, "/stages/1/high") == nullptr);
        panel.reveal_pin(pins(editor)[0]);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const kit::record_item *high = row_in(MIXER, "/stages/1/high");
        REQUIRE(high != nullptr);
        CHECK(panel.reveal().highlighted() == high->id);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - reveal_pin lights a component pin's header, an entity pin's block, a script's row") {
        editor_test::headless_editor editor = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        register_script_class(editor, "Game.Tuned", {"speed"});
#endif
        const std::string guid = editor.create_entity("Thing");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Tuned"}}));
#endif
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(1);
        draw(editor, panel, scope);

        SUBCASE("a component pin: its section's header") {
            (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"component", "transform"}}));
            panel.reveal_pin(pins(editor)[0]);
            draw(editor, panel, scope);
            REQUIRE(section_of(TRANSFORM) != nullptr);
            CHECK(panel.reveal().highlighted() == section_of(TRANSFORM)->id);
        }
        SUBCASE("an entity pin: the entity block") {
            (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
            panel.reveal_pin(pins(editor)[0]);
            draw(editor, panel, scope);
            const kit::record_item *block = record().find(inspector_panel::ENTITY_BLOCK_KEY);
            REQUIRE(block != nullptr);
            CHECK(panel.reveal().highlighted() == block->id);
            const theme_colour band = uiKit.kit().tokens().colour(kit::colour_token::PERSIST_SOFT);
            CHECK(kit_test::count_vertices(*content_window()->DrawList, band) > 0);
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        SUBCASE("a script's field: its row in the script's section") {
            (void) editor.ok(
              "play.persist",
              core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}})
            );
            panel.reveal_pin(pins(editor)[0]);
            CHECK(panel.reveal().section() == SCRIPT_SECTION);
            draw(editor, panel, scope);
            const kit::record_item *speed = row_in(SCRIPT_SECTION, "/scripts/0/fields/speed");
            REQUIRE(speed != nullptr);
            CHECK(panel.reveal().highlighted() == speed->id);
        }
        SUBCASE("a script's values: its section's header") {
            (void) editor.ok(
              "play.persist",
              core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields"}})
            );
            panel.reveal_pin(pins(editor)[0]);
            CHECK(panel.reveal().row().empty());
            draw(editor, panel, scope);
            CHECK(panel.reveal().highlighted() == section_of(SCRIPT_SECTION)->id);
        }
#endif
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a reveal its draw does not meet is dropped, lighting nothing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        persist_entry missing = {};
        missing.entity = uuid_of(guid);
        missing.scope = persist_scope::FIELD;
        missing.component = std::string(SPRITE);
        missing.path = "conjure.renderer.sprite.colour";
        missing.pointer = "/colour";
        panel.reveal_pin(missing);
        for (u32 frame = 0; frame < kit::REVEAL_PATIENCE; ++frame) {
            CHECK(panel.reveal().pending());
            draw(editor, panel, scope);
        }
        CHECK_FALSE(panel.reveal().pending());
        CHECK(panel.reveal().highlighted() == 0);
    }

    TEST_CASE("inspector_panel - section_key is the registered name, a script entry's its index") {
        CHECK(inspector_panel::section_key(TRANSFORM, "/position") == TRANSFORM);
        CHECK(inspector_panel::section_key(TRANSFORM, "") == TRANSFORM);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(inspector_panel::section_key(SCRIPT, "/scripts/2/fields/speed") == std::string(SCRIPT) + "[2]");
        CHECK(inspector_panel::section_key(SCRIPT, "/scripts/12") == std::string(SCRIPT) + "[12]");
        // Outside every entry (the component, a malformed pointer): the first.
        CHECK(inspector_panel::section_key(SCRIPT, "") == SCRIPT_SECTION);
        CHECK(inspector_panel::section_key(SCRIPT, "/scripts/x/fields") == SCRIPT_SECTION);
#endif
    }

    /*-----------------------------------------------------------------------*/
    // Enforcement (04b 3.16.7)

    TEST_CASE("inspector_panel - zero canary and zero stock items in every built-in theme at 100 and 150 %, during "
      "play [kit_conformance]") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        register_script_class(editor, "Game.Tuned", {"speed"});
#endif
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/sweep"}}));
        for (const std::string_view type : {"sprite", "camera", "test.inspector_mixer"}) {
            (void) editor.ok("component.add", core::json::object({{"entity", root}, {"type", std::string(type)}}));
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok("script.attach", core::json::object({{"entity", root}, {"className", "Game.Tuned"}}));
#endif
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({root, other})}}));
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", root}, {"path", "transform.position"}}));
        move_to(editor, root, 2.0f, 0.0f, 0.0f);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(math::vec2(1200.0f, 2400.0f));
        editor_test::ui_kit uiKit;
        kit_test::kit_probe_scope probe;
        constexpr ImVec2 SWEEP_PANEL = ImVec2(510.0f, 2200.0f);
        // editor UX round 2, item 12: the sweep also opens the settings menu and turns Advanced on, so the menu, the
        // Entity section's Guid row and the entity's own components are drawn too.
        draw(editor, panel, scope, SWEEP_PANEL);
        activate(editor, panel, scope, record().find(inspector_panel::SETTINGS_KEY)->id);
        click_menu_item(editor, panel, scope, inspector_panel::ADVANCED_ITEM);
        REQUIRE(panel.advanced());
        for (const std::string_view theme : kit_test::builtin_theme_names()) {
            for (const f32 uiScale : {1.0f, 1.5f}) {
                CAPTURE(theme);
                CAPTURE(uiScale);
                editor.context().themes().request(theme);
                uiKit.kit().apply_theme(editor.context().themes().active(), uiScale);
                draw(editor, panel, scope, SWEEP_PANEL);
                probe.reset();
                draw(editor, panel, scope, SWEEP_PANEL);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
                CHECK(row_in(ENTITY_SECTION, inspector_panel::GUID_KEY) != nullptr);
                // The settings menu open.
                ImGui::ActivateItemByID(record().find(inspector_panel::SETTINGS_KEY)->id);
                draw(editor, panel, scope, SWEEP_PANEL);
                probe.reset();
                draw(editor, panel, scope, SWEEP_PANEL);
                CHECK(menu_item(inspector_panel::ADVANCED_ITEM) != nullptr);
                CHECK(probe.stock_items() == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
                kit_test::key(ImGuiKey_Escape, true);
                draw(editor, panel, scope, SWEEP_PANEL);
                kit_test::key(ImGuiKey_Escape, false);
                draw(editor, panel, scope, SWEEP_PANEL);
            }
        }
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("inspector_panel - Skylight time edits the rotation in one Undo and stores no second clock") {
        constexpr std::string_view TYPE = "conjure.renderer.skylight";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Sun");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", TYPE}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(row_in(TYPE, "/dayClock") != nullptr);
        type_into(editor, panel, scope, number_in(TYPE, "/glow", 0).id, "3");
        type_into(editor, panel, scope, number_in(TYPE, "/dayLength", 0).id, "15");
        const auto settings = value_of(editor, guid, TYPE);
        CHECK(settings.root()["glow"].as_f32() == 3.0f);
        CHECK(settings.root()["dayLength"].as_f32() == 15.0f);
        CHECK_FALSE(settings.root().contains("timeOfDay"));
        const auto depth = editor.context().undo().cursor();
        const auto position = [&]() {
            const auto pose = editor.scene().world_transform_of(editor.scene().find_guid(uuid_of(guid)));
            REQUIRE(pose.has_value());
            return pose->up();
        };
        const auto set = [&](const char *text) {
            type_into(editor, panel, scope, number_in(TYPE, "/timeOfDay", 0).id, text);
        };
        set("6");
        CHECK(editor.context().undo().cursor() == depth + 1);
        CHECK(position().z == doctest::Approx(-1.0f));
        CHECK(value_of(editor, guid, TYPE) == settings);
        (void) editor.ok("history.undo");
        CHECK(position().y == doctest::Approx(1.0f));
        (void) editor.ok("history.redo");
        CHECK(position().z == doctest::Approx(-1.0f));
        draw(editor, panel, scope);
        set("18");
        CHECK(position().z == doctest::Approx(1.0f));
        set("24");
        CHECK(position().y == doctest::Approx(-1.0f));

        // Local X points straight up. Noon now lies on world +Z.
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.rotation"},
          {"value", core::json::array({0.0f, 0.0f, 0.70710677f, 0.70710677f})},
        }));
        draw(editor, panel, scope);
        set("12");
        CHECK(position().z == doctest::Approx(1.0f));
        (void) editor.ok("play.start");
        select(editor, guid);
        draw(editor, panel, scope);
        set("0");
        CHECK(position().z == doctest::Approx(-1.0f));
        (void) editor.ok("play.stop");
        CHECK(position().z == doctest::Approx(1.0f));
    }

    TEST_CASE("inspector_panel - Skylight time crosses an empty group and turns the whole selection together") {
        constexpr std::string_view TYPE = "conjure.renderer.skylight";
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Sun rig");
        const auto middle = editor.create_entity("Group", root);
        const auto child = editor.create_entity("Grouped sun", middle);
        const auto other = editor.create_entity("Separate sun");
        for (const auto &sun : {root, child, other}) {
            (void) editor.ok("component.add", core::json::object({{"entity", sun}, {"type", TYPE}}));
        }
        (void) editor.ok("component.set", core::json::object({
          {"entity", root}, {"path", "transform.rotation"},
          {"value", core::json::array({-0.70710677f, 0.0f, 0.0f, 0.70710677f})},
        }));
        // The saved group contributes only its place in the hierarchy.
        const auto group = editor.scene().find_guid(uuid_of(middle));
        auto &world = editor.scene().world();
        CONJURE_REQUIRE_OK(world.remove<scene::local_transform>(group));
        CONJURE_REQUIRE_OK(world.remove<scene::world_transform>(group));
        CONJURE_REQUIRE_OK(world.remove<scene::render_world_transform>(group));
        CONJURE_REQUIRE_OK(world.remove<scene::transform_state>(group));
        bool selectRoot = false;
        SUBCASE("use the existing turn above the group") {
            select_all(editor, std::array{other, child});
        }
        SUBCASE("use the proposed turn above the group") {
            selectRoot = true;
            select_all(editor, std::array{other, root, child});
        }
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto up = [&](const std::string &guid) {
            const auto pose = editor.scene().world_transform_of(editor.scene().find_guid(uuid_of(guid)));
            REQUIRE(pose.has_value());
            return pose->up();
        };
        const auto set = [&](const char *text) {
            type_into(editor, panel, scope, number_in(TYPE, "/timeOfDay", 0).id, text);
        };
        const auto refused = [] {
            return std::ranges::any_of(record().items(), [](const kit::record_item &item) {
                return text_of(item) == "Couldn't set the time of day.";
            });
        };
        const auto depth = editor.context().undo().cursor();
        CHECK(up(child).z == doctest::Approx(-1.0f));
        CHECK(up(other).y == doctest::Approx(1.0f));
        // Valid at the primary's 06:00, division by zero on the other sun at noon.
        set("12 / (12 - —)");
        CHECK(refused());
        CHECK(editor.context().undo().cursor() == depth);
        CHECK(up(child).z == doctest::Approx(-1.0f));
        CHECK(up(other).y == doctest::Approx(1.0f));
        set("18");
        CHECK_FALSE(refused());
        CHECK(editor.context().undo().cursor() == depth + 1);
        CHECK(up(child).z == doctest::Approx(1.0f));
        CHECK(up(other).z == doctest::Approx(1.0f));
        CHECK(up(root).z == doctest::Approx(selectRoot ? 1.0f : -1.0f));
        CHECK_FALSE(world.has<scene::local_transform>(group));
        (void) editor.ok("history.undo");
        CHECK(up(root).z == doctest::Approx(-1.0f));
        CHECK(up(child).z == doctest::Approx(-1.0f));
        CHECK(up(other).y == doctest::Approx(1.0f));
    }

    TEST_CASE("inspector_panel - Skylight sums use each hour and a drag commits the primary hour on release") {
        constexpr std::string_view TYPE = "conjure.renderer.skylight";
        editor_test::headless_editor editor = {};
        std::array suns = {editor.create_entity("Sun A"), editor.create_entity("Sun B")};
        // Keep the primary distinct from the first guid in the sorted selection.
        if (uuid_of(suns[1]) < uuid_of(suns[0])) {
            std::swap(suns[0], suns[1]);
        }
        for (const auto &sun : suns) {
            (void) editor.ok("component.add", core::json::object({{"entity", sun}, {"type", TYPE}}));
        }
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto field = [&]() -> const kit::record_item & { return number_in(TYPE, "/timeOfDay", 0); };
        const auto type = [&](const char *text) { type_into(editor, panel, scope, field().id, text); };
        const auto hour = [&](usize index) {
            const auto pose = editor.scene().world_transform_of(editor.scene().find_guid(uuid_of(suns[index])));
            REQUIRE(pose.has_value());
            const auto up = pose->up();
            return 12.0f + std::atan2(up.z, up.y) * (12.0f / math::PI);
        };
        const auto check = [&](f32 morning, f32 evening) {
            CHECK(std::abs(hour(0) - morning) < 0.0001f);
            CHECK(std::abs(hour(1) - evening) < 0.0001f);
        };
        for (usize index = 0; index < suns.size(); ++index) {
            select(editor, suns[index]);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            type(index == 0 ? "6" : "18");
        }
        select_all(editor, suns);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        check(6.0f, 18.0f);
        const auto &undo = editor.context().undo();
        const auto depth = undo.cursor();
        SUBCASE("each hour has its own result and limit") {
            type("— + 2");
            check(8.0f, 20.0f);
            CHECK(undo.cursor() == depth + 1);
            (void) editor.ok("history.undo");
            check(6.0f, 18.0f);
            (void) editor.ok("history.redo");
            check(8.0f, 20.0f);
            draw(editor, panel, scope);
            type("— + 3");
            check(11.0f, 23.0f);
            type("— + 2");
            CHECK(std::abs(hour(0) - 13.0f) < 0.0001f);
            const auto midnight = hour(1);
            CHECK(std::min(std::abs(midnight), std::abs(midnight - 24.0f)) < 0.0001f);
        }
        SUBCASE("a drag previews the last selected sun and commits both together") {
            const auto start = centre_of(field());
            ImGuiIO &io = ImGui::GetIO();
            io.AddMousePosEvent(start.x, start.y);
            draw(editor, panel, scope);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            draw(editor, panel, scope);
            for (const f32 moved : {20.0f, 40.0f, 60.0f}) {
                io.AddMousePosEvent(start.x + moved, start.y);
                draw(editor, panel, scope);
                check(6.0f, 18.0f);
                CHECK(undo.cursor() == depth);
            }
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            draw(editor, panel, scope);
            const auto dragged = hour(1);
            CHECK(dragged > 18.0f);
            CHECK(dragged < 20.0f);
            check(dragged, dragged);
            CHECK(undo.cursor() == depth + 1);
            (void) editor.ok("history.undo");
            check(6.0f, 18.0f);
        }
    }

    TEST_CASE("inspector_panel - a local volume has its own switch and edits the selected shape") {
        constexpr std::string_view TYPE = "conjure.renderer.post_process_volume";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Cave");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY)).id);
        kit_test::type_text("volume");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, CONJURE_REQUIRE_NOT_NULL(menu_item(TYPE)).id);
        REQUIRE(has_component(editor, guid, TYPE));
        draw(editor, panel, scope);
        CHECK(row_in(TYPE, "/size") != nullptr);
        CHECK(row_in(TYPE, "/radius") == nullptr);
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "post_process_volume.shape"}, {"value", "SPHERE"},
        }));
        draw(editor, panel, scope);
        CHECK(row_in(TYPE, "/size") == nullptr);
        CHECK(row_in(TYPE, "/radius") != nullptr);
        const auto &header = CONJURE_REQUIRE_NOT_NULL(section_of(TYPE));
        const auto &toggle = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::CHECKBOX, header.bounds));
        const auto depth = editor.context().undo().cursor();
        activate(editor, panel, scope, toggle.id);
        CHECK(editor.context().undo().cursor() == depth + 1);
        const auto enabled = [&] {
            return editor.ok("component.get", core::json::object({{"entity", guid}, {"path", TYPE}}));
        };
        CHECK_FALSE(enabled().root()["enabled"].as_bool(true));
        (void) editor.ok("history.undo");
        CHECK(enabled().root()["enabled"].as_bool());
    }

    TEST_CASE("inspector_panel - Add Component and the section both say Particle Emitter") {
        constexpr std::string_view EMITTER = "conjure.renderer.particle_emitter";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Spray");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &add = CONJURE_REQUIRE_NOT_NULL(record().find(inspector_panel::ADD_COMPONENT_KEY));
        activate(editor, panel, scope, add.id);
        kit_test::type_text("Particle");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &item = CONJURE_REQUIRE_NOT_NULL(menu_item(EMITTER));
        CHECK(text_of(item) == "Particle Emitter Rendering");
        activate(editor, panel, scope, item.id);
        REQUIRE(has_component(editor, guid, EMITTER));
        draw(editor, panel, scope);
        const auto &section = CONJURE_REQUIRE_NOT_NULL(section_of(EMITTER));
        CHECK(text_of(section) == "Particle Emitter");
    }

    TEST_CASE("inspector_panel - Particle Emitter labels Spread in degrees and stores radians") {
        constexpr std::string_view EMITTER = "conjure.renderer.particle_emitter";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Spray");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", EMITTER}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(EMITTER, "/spreadRadians"));
        CHECK(text_of(row) == "Spread");
        const auto &field = number_in(EMITTER, "/spreadRadians", 0);
        CHECK(text_of(field).ends_with(kit::ANGLE_UNIT));
        type_into(editor, panel, scope, field.id, "90");
        const auto stored = value_of(editor, guid, "particle_emitter.spreadRadians");
        CHECK(stored.root().as_f32() == doctest::Approx(1.5707963f));
    }
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("inspector_panel - a pasted joint names a missing partner instead of connecting to the world") {
        component_menu_rig rig = {};
        auto &editor = rig.editor;
        const auto [source, target] = create_pair(editor);
        const auto frame = editor.create_entity("Frame");
        (void) editor.ok("component.add", core::json::object({
          {"entity", source}, {"type", "joint"}, {"value", core::json::object({{"other", frame}, {"toWorld", false}})},
        }));
        constexpr std::string_view JOINT = "conjure.physics.joint";
        rig.inspect(source);
        rig.menu(JOINT);
        rig.choose(COPY_VALUES);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", frame}}));
        rig.inspect(target);
        const testing::log_capture logs;
        rig.settings();
        CHECK_FALSE(logs.contains("Pasted with missing references"));
        rig.choose(PASTE_NEW);
        const auto joint = value_of(editor, target, JOINT);
        CHECK(joint.root()["other"].is_null());
        CHECK_FALSE(joint.root()["toWorld"].as_bool(true));
        CHECK(logs.contains(core::log_level::WARN, "Pasted with missing references: Other (" + frame));
        const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(JOINT, "/other"));
        const auto &field = CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::DROPDOWN, row.bounds));
        CHECK(text_of(field).find("Missing Object") != std::string_view::npos);
    }

    TEST_CASE("inspector_panel - a deleted joint partner shows Missing Object until Undo restores the link") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        const auto frame = editor.create_entity("Frame");
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"other", frame}, {"toWorld", false}})},
        }));
        select(editor, door);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const auto shown = [&]() {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto *row = row_in("conjure.physics.joint", "/other");
            REQUIRE(row != nullptr);
            const auto *field = inside(kit::widget_kind::DROPDOWN, row->bounds);
            REQUIRE(field != nullptr);
            return std::string(text_of(*field));
        };
        CHECK(shown().find("Frame") != std::string::npos);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", frame}}));
        CHECK(shown().find("Missing Object") != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK(shown().find("Frame") != std::string::npos);
    }

    TEST_CASE("inspector_panel - Physics offers Moving Platform and explains a missing support") {
        constexpr std::string_view PLATFORM = "conjure.physics.moving_platform";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Deck");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, record().find(inspector_panel::ADD_COMPONENT_KEY)->id);
        kit_test::type_text("Physics");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        REQUIRE(menu_item(PLATFORM) != nullptr);
        CHECK(text_of(*menu_item(PLATFORM)) == "Moving Platform Physics");
        CHECK(menu_item("conjure.physics.box_collider") != nullptr);
        CHECK(menu_item("conjure.physics.rigid_body") != nullptr);
        CHECK(menu_item(SPRITE) == nullptr);
        activate(editor, panel, scope, menu_item(PLATFORM)->id);
        REQUIRE(has_component(editor, guid, PLATFORM));
        const auto warned = [&]() {
            draw(editor, panel, scope);
            REQUIRE(section_of(PLATFORM) != nullptr);
            CHECK(text_of(*section_of(PLATFORM)) == "Moving Platform");
            CHECK(row_in(PLATFORM, "/reserved") == nullptr);
            return std::ranges::any_of(record().items(), [](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL && text_of(item) == "Needs a moving rigid body";
            });
        };
        CHECK(warned());
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_component(editor, guid, PLATFORM));
        (void) editor.ok("history.redo");
        CHECK(warned());
        SUBCASE("a static body does not carry loads") {
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", "rigid_body"}, {"value", core::json::object({{"motionType", "STATIC"}})},
            }));
            CHECK(warned());
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "rigid_body.motionType"}, {"value", "KINEMATIC"},
            }));
        }
        SUBCASE("a controller can be the platform") {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "character_controller"}}));
        }
        CHECK_FALSE(warned());
    }

    TEST_CASE("inspector_panel - One Way names each local axis and its sign") {
        constexpr std::string_view BOX = "conjure.physics.box_collider";
        constexpr std::array<std::pair<std::string_view, std::string_view>, 7> FACES = {{
            {"OFF", "Off"}, {"UP", "Up (+Y)"}, {"DOWN", "Down (-Y)"}, {"RIGHT", "Right (+X)"},
            {"LEFT", "Left (-X)"}, {"FORWARD", "Forward (-Z)"}, {"BACK", "Back (+Z)"}
        }};
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Deck");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", BOX}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        for (const auto &[side, label] : FACES) {
            CAPTURE(side);
            if (side != "OFF") {
                (void) editor.ok("component.set", core::json::object({
                  {"entity", guid}, {"path", "box_collider.oneWay"}, {"value", side}
                }));
            }
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const auto *row = row_in(BOX, "/oneWay");
            REQUIRE(row != nullptr);
            CHECK(text_of(*row) == "One way");
            const auto *choice = inside(kit::widget_kind::DROPDOWN, row->bounds);
            REQUIRE(choice != nullptr);
            CHECK(text_of(*choice) == label);
        }
    }

    TEST_CASE("inspector_panel - a character shows its ride and departure settings") {
        constexpr std::string_view CONTROLLER = "conjure.physics.character_controller";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Rider");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", CONTROLLER}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *ride = row_in(CONTROLLER, "/rideMovingGround");
        REQUIRE(ride != nullptr);
        CHECK(text_of(*ride) == "Ride Moving Ground");
        const auto *leaving = row_in(CONTROLLER, "/whenLeavingAPlatform");
        REQUIRE(leaving != nullptr);
        CHECK(text_of(*leaving) == "When Leaving a Platform");
        const auto *choice = inside(kit::widget_kind::DROPDOWN, leaving->bounds);
        REQUIRE(choice != nullptr);
        CHECK(text_of(*choice) == "Keep Sideways Speed");
    }

    TEST_CASE("inspector_panel - a rider can keep all but the downward speed") {
        constexpr std::string_view CONTROLLER = "conjure.physics.character_controller";
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Rider");
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", CONTROLLER},
          {"value", core::json::object({{"whenLeavingAPlatform", "KEEP_ALL_BUT_DOWNWARD_SPEED"}})},
        }));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto *leaving = row_in(CONTROLLER, "/whenLeavingAPlatform");
        REQUIRE(leaving != nullptr);
        const auto *choice = inside(kit::widget_kind::DROPDOWN, leaving->bounds);
        REQUIRE(choice != nullptr);
        CHECK(text_of(*choice) == "Keep All But Downward Speed");
    }

    TEST_CASE("inspector_panel - To World shows and removes the partner pin") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"toWorld", false}})},
        }));
        select(editor, door);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view JOINT = "conjure.physics.joint";
        alt_click_row(editor, panel, scope, JOINT, "/toWorld");
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == "/other");
        draw(editor, panel, scope);
        for (const auto *pointer : {"/other", "/toWorld"}) {
            const auto *mark = record().find_id(row_pin(JOINT, pointer));
            REQUIRE(mark != nullptr);
            CHECK(text_of(*mark).starts_with("Pinned"));
        }
        alt_click_row(editor, panel, scope, JOINT, "/toWorld");
        CHECK(pins(editor).empty());
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("inspector_panel - Alt+click pins a whole property and again unpins it, starting no edit and no undo "
      "entry of its own, pinned again Stop keeps it as one undo entry, and play.persisted lists it") {
        // editor UX round 2, item 14d.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const std::string before = position_of(editor, guid).to_string();
        const usize playEntries = editor.context().undo().entries().size();
        // On a value field of a rotation (one property, its angles never pinned alone), not its label: the whole
        // property, and no edit starts.
        const math::vec2 onField = centre_of(number_in(TRANSFORM, "/rotation", 1));
        alt_click(editor, panel, scope, onField);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        CHECK(pins(editor)[0].pointer == "/rotation");
        CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
        CHECK(ImGui::GetCurrentContext()->TempInputId == 0);
        CHECK(editor.context().undo().entries().size() == playEntries);
        CHECK(position_of(editor, guid).to_string() == before);
        // Again: unpinned.
        alt_click(editor, panel, scope, onField);
        CHECK(pins(editor).empty());
        CHECK(editor.context().undo().entries().size() == playEntries);
        // Pinned again, on its label; the protocol lists it.
        alt_click_row(editor, panel, scope, TRANSFORM, "/position");
        REQUIRE(pins(editor).size() == 1);
        const core::json::document listed = editor.ok("play.persisted");
        REQUIRE(listed.root()["entries"].size() == 1);
        CHECK(listed.root()["entries"][0]["path"].as_string() == POSITION_PATH);
        move_to(editor, guid, 4.0f, 5.0f, 6.0f);
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(5.0f));
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == entries + 1);
        CHECK(history.back()->label == "Persist from play (1)");
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).to_string() == before);
    }

    TEST_CASE("inspector_panel - #420 a click on the pin a row shows under the pointer pins its whole value, which "
      "Stop keeps as one undo entry, and no row shows one while editing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        const auto rest_on = [&](const math::vec2 &at) {
            io.AddMousePosEvent(at.x, at.y);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        };
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // Editing: nothing can be pinned.
        rest_on(centre_of(number_in(TRANSFORM, "/position", 1)));
        CHECK(row_pin(TRANSFORM, "/position") == 0);
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const std::string before = position_of(editor, guid).to_string();
        // On Position's Y: its row offers the pin, no other row does.
        rest_on(centre_of(number_in(TRANSFORM, "/position", 1)));
        REQUIRE(row_pin(TRANSFORM, "/position") != 0);
        CHECK(row_pin(TRANSFORM, "/rotation") == 0);
        const kit::record_item offered = *record().find_id(row_pin(TRANSFORM, "/position"));
        CHECK(text_of(offered).starts_with("Pin: keep this value"));
        CHECK(pins(editor).empty());
        // The click on it keeps the whole position, wherever the pointer came from, and edits nothing.
        rest_on(centre_of(offered));
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(pins(editor).empty());
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        CHECK(pins(editor)[0].pointer == "/position");
        CHECK(position_of(editor, guid).to_string() == before);
        io.AddMousePosEvent(-1000.0f, -1000.0f);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(text_of(*record().find_id(row_pin(TRANSFORM, "/position"))).starts_with("Pinned"));
        move_to(editor, guid, 4.0f, 5.0f, 6.0f);
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(5.0f));
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == entries + 1);
        CHECK(history.back()->label == "Persist from play (1)");
    }

    TEST_CASE("inspector_panel - #420 the pin offered in a component added during play says it keeps all of it") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        const auto offered_on = [&](std::string_view section, std::string_view row) {
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *found = row_in(section, row);
            REQUIRE_MESSAGE(found != nullptr, row);
            // On the label, near the row's top.
            io.AddMousePosEvent(found->bounds.min.x + 40.0f, found->bounds.min.y + 11.0f);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *pin = record().find_id(row_pin(section, row));
            REQUIRE_MESSAGE(pin != nullptr, row);
            return *pin;
        };
        constexpr std::string_view ADDED = "Pin: added during play, so this keeps the whole component.";
        (void) editor.ok("play.start");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(SPRITE)}}));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "layer"}}));
        // The transform was there when play started: a pin of a value in it keeps that value.
        CHECK(text_of(offered_on(TRANSFORM, "/position")).starts_with("Pin: keep this value"));
        CHECK(text_of(offered_on(ENTITY_SECTION, inspector_panel::LAYER_KEY)).starts_with(ADDED));
        // The row's menu says the same, in the component added and only there.
        const auto menu_offers = [&](std::string_view section, std::string_view row, std::string_view item) {
            const kit::record_item *found = row_in(section, row);
            REQUIRE_MESSAGE(found != nullptr, row);
            right_click(
              editor,
              panel,
              scope,
              math::vec2(found->bounds.min.x + 60.0f, found->bounds.min.y + 11.0f)
            );
            CHECK_MESSAGE((menu_item(PIN_COMPONENT_ITEM) != nullptr) == (item == PIN_COMPONENT_ITEM), row);
            CHECK_MESSAGE((menu_item(PIN_VALUE_ITEM) != nullptr) == (item == PIN_VALUE_ITEM), row);
            kit_test::key(ImGuiKey_Escape, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Escape, false);
            draw(editor, panel, scope);
        };
        menu_offers(TRANSFORM, "/position", PIN_VALUE_ITEM);
        menu_offers(SPRITE, "/size", PIN_COMPONENT_ITEM);
        menu_offers(ENTITY_SECTION, inspector_panel::LAYER_KEY, PIN_COMPONENT_ITEM);
        const kit::record_item offered = offered_on(SPRITE, "/size");
        CHECK(text_of(offered).starts_with(ADDED));
        const math::vec2 at = centre_of(offered);
        io.AddMousePosEvent(at.x, at.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::COMPONENT);
        CHECK(pins(editor)[0].component == SPRITE);
        (void) editor.ok("play.stop");
        // An entity created during play is kept whole, whatever is pinned on it: its block says so, its rows do not.
        (void) editor.ok("play.start");
        select(editor, editor.create_entity("Newcomer"));
        CHECK(text_of(offered_on(TRANSFORM, "/position")).starts_with("Pin: keep this value"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - #420 a row's menu pins and unpins its whole value while the game runs, greyed under a "
      "wider pin") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        // An entity with a layer of its own: only then is the Layer row's value there to pin.
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "layer"}, {"value", core::json::object({{"index", 2}})}})
        );
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages")->id);
        const auto close_menu = [&]() {
            kit_test::key(ImGuiKey_Escape, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Escape, false);
            draw(editor, panel, scope);
        };
        const auto open_menu = [&](std::string_view section, kit::widget_kind kind, std::string_view key) {
            const kit::record_item *item = in_section(section, kind, key);
            REQUIRE_MESSAGE(item != nullptr, key);
            right_click(
              editor,
              panel,
              scope,
              math::vec2(item->bounds.min.x + 60.0f, item->bounds.min.y + 11.0f)
            );
            REQUIRE(menu_item(COPY_FIELD_NAME_ITEM) != nullptr);
        };
        // Editing: the menu copies the name and offers no pin.
        open_menu(TRANSFORM, kit::widget_kind::PROPERTY_ROW, "/position");
        CHECK(menu_item(PIN_VALUE_ITEM) == nullptr);
        CHECK(menu_item(UNPIN_VALUE_ITEM) == nullptr);
        close_menu();

        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        struct target {
            std::string_view section = {};
            kit::widget_kind kind = kit::widget_kind::PROPERTY_ROW;
            std::string_view key = {};
            std::string_view pointer = {};
        };
        const std::array<target, 4> targets = {{
            {TRANSFORM, kit::widget_kind::PROPERTY_ROW, "/position", "/position"},
            {MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages", "/stages"},
            {MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages/1", "/stages/1"},
            {ENTITY_SECTION, kit::widget_kind::PROPERTY_ROW, inspector_panel::LAYER_KEY, "/index"},
        }};
        for (const target &each : targets) {
            CAPTURE(each.key);
            open_menu(each.section, each.kind, each.key);
            CHECK(menu_item(UNPIN_VALUE_ITEM) == nullptr);
            click_menu_item(editor, panel, scope, PIN_VALUE_ITEM);
            REQUIRE(pins(editor).size() == 1);
            CHECK(pins(editor)[0].scope == persist_scope::FIELD);
            CHECK(pins(editor)[0].pointer == each.pointer);
            open_menu(each.section, each.kind, each.key);
            CHECK(menu_item(PIN_VALUE_ITEM) == nullptr);
            click_menu_item(editor, panel, scope, UNPIN_VALUE_ITEM);
            CHECK(pins(editor).empty());
        }
        // One number pinned alone: the row's menu keeps all of the value.
        alt_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/position", 1)));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == "/position/1");
        open_menu(TRANSFORM, kit::widget_kind::PROPERTY_ROW, "/position");
        click_menu_item(editor, panel, scope, PIN_VALUE_ITEM);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].pointer == "/position");
        // The whole component pinned: a value of it cannot be let go here, and activating the entry does nothing.
        activate(editor, panel, scope, header_pin(TRANSFORM));
        REQUIRE(pins(editor).size() == 1);
        REQUIRE(pins(editor)[0].scope == persist_scope::COMPONENT);
        open_menu(TRANSFORM, kit::widget_kind::PROPERTY_ROW, "/position");
        const kit::record_item *covered = menu_item(UNPIN_VALUE_ITEM);
        REQUIRE(covered != nullptr);
        CHECK(covered->has(kit::item_state_flags::DISABLED));
        activate(editor, panel, scope, covered->id);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::COMPONENT);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - #430 a row's menu resets, copies and pastes its value, each one undo step") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages")->id);
        capture_clipboard();
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        const kit::widget_kind group = kit::widget_kind::PROPERTY_GROUP;

        // At the default, with nothing on the clipboard: only the copies can be chosen, and nothing pins outside play.
        open_field_menu(editor, panel, scope, MIXER, row, "/volume");
        CHECK_FALSE(can_choose(RESET_VALUE_ITEM));
        CHECK(can_choose(COPY_VALUE_ITEM));
        CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
        CHECK(menu_item(PIN_VALUE_ITEM) == nullptr);
        close_menu(editor, panel, scope);

        struct target {
            kit::widget_kind kind = kit::widget_kind::PROPERTY_ROW;
            std::string_view key = {};
            std::string_view path = {};
            std::string_view text = {};
        };
        const std::array<target, 4> targets = {{
            {row, "/volume", "volume", "0.5"},
            {group, "/tone", "tone", R"({"low":2.0,"high":3.0})"},
            {row, "/stages/1/high", "stages[1].high", "8.0"},
            {group, "/stages", "stages", R"([{"low":4.0,"high":5.0},{"low":6.0,"high":7.0}])"},
        }};
        for (const target &each : targets) {
            CAPTURE(each.key);
            const std::string path = std::string(MIXER) + "." + std::string(each.path);
            const core::json::document start = value_of(editor, guid, path);
            const core::json::document pasted = core::json::document::parse(each.text).value();
            gClipboard = each.text;
            open_field_menu(editor, panel, scope, MIXER, each.kind, each.key);
            REQUIRE(can_choose(PASTE_VALUE_ITEM));
            click_menu_item(editor, panel, scope, PASTE_VALUE_ITEM);
            CHECK(same_json_value(value_of(editor, guid, path).root(), pasted.root()));

            gClipboard.clear();
            open_field_menu(editor, panel, scope, MIXER, each.kind, each.key);
            click_menu_item(editor, panel, scope, COPY_VALUE_ITEM);
            const core::result<core::json::document> copied = core::json::document::parse(gClipboard);
            CONJURE_REQUIRE_OK(copied);
            CHECK(same_json_value(copied.value().root(), pasted.root()));

            open_field_menu(editor, panel, scope, MIXER, each.kind, each.key);
            REQUIRE(can_choose(RESET_VALUE_ITEM));
            click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
            CHECK(same_json_value(value_of(editor, guid, path).root(), start.root()));
            // One step each: the reset, then the paste.
            (void) editor.ok("history.undo");
            CHECK(same_json_value(value_of(editor, guid, path).root(), pasted.root()));
            (void) editor.ok("history.undo");
            CHECK(same_json_value(value_of(editor, guid, path).root(), start.root()));
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        }
    }

    TEST_CASE("inspector_panel - #430 a label lights up while its value is not the default, a group's with one inside "
      "it, a pinned one stays in its own colour") {
        editor_test::headless_editor editor = {};
        register_mixer(editor);
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", std::string(MIXER)}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        panel.set_advanced(true);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        activate(editor, panel, scope, in_section(MIXER, kit::widget_kind::PROPERTY_GROUP, "/stages")->id);
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        const kit::widget_kind group = kit::widget_kind::PROPERTY_GROUP;
        const auto ink = [](std::string_view section, kit::widget_kind kind, std::string_view key) {
            const kit::record_item *item = in_section(section, kind, key);
            REQUIRE_MESSAGE(item != nullptr, key);
            return item->text;
        };
        const auto set = [&](std::string_view path, const core::json::document &value) {
            (void) editor.ok("component.set", core::json::object({{"entity", guid}, {"path", path}, {"value", value}}));
            draw(editor, panel, scope);
            draw(editor, panel, scope);
        };
        for (const std::string_view key : {"/volume", "/stages/1/high", "/stages/0/high"}) {
            CAPTURE(key);
            CHECK(ink(MIXER, row, key) == kit::colour_token::MUTED);
        }
        CHECK(ink(MIXER, group, "/stages") == kit::colour_token::MUTED);
        CHECK(ink(TRANSFORM, row, "/scale") == kit::colour_token::MUTED);
        CHECK(ink(ENTITY_SECTION, row, inspector_panel::LAYER_KEY) == kit::colour_token::MUTED);
        set(std::string(MIXER) + ".stages[1].high", core::json::document::parse("8").value());
        CHECK(ink(MIXER, row, "/stages/1/high") == kit::colour_token::BODY_TEXT);
        CHECK(ink(MIXER, group, "/stages/1") == kit::colour_token::BODY_TEXT);
        CHECK(ink(MIXER, group, "/stages") == kit::colour_token::BODY_TEXT);
        CHECK(ink(MIXER, group, "/stages/0") == kit::colour_token::MUTED);
        CHECK(ink(MIXER, row, "/volume") == kit::colour_token::MUTED);
        set("transform.scale", core::json::array({2.0f, 1.0f, 1.0f}));
        CHECK(ink(TRANSFORM, row, "/scale") == kit::colour_token::BODY_TEXT);
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid},
          {"type", "layer"},
          {"value", core::json::object({{"index", 2}})},
        }));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(ink(ENTITY_SECTION, row, inspector_panel::LAYER_KEY) == kit::colour_token::BODY_TEXT);
        // No default is known for the guid, which nobody edits.
        CHECK(ink(ENTITY_SECTION, row, inspector_panel::GUID_KEY) == kit::colour_token::MUTED);
        // The value back at its default by hand: grey again.
        set("transform.scale", core::json::array({1.0f, 1.0f, 1.0f}));
        CHECK(ink(TRANSFORM, row, "/scale") == kit::colour_token::MUTED);
        set("transform.scale", core::json::array({2.0f, 1.0f, 1.0f}));
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(ink(TRANSFORM, row, "/scale") == kit::colour_token::BODY_TEXT);
        alt_click_row(editor, panel, scope, TRANSFORM, "/scale");
        draw(editor, panel, scope);
        CHECK(ink(TRANSFORM, row, "/scale") == kit::colour_token::PERSIST);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - #430 a paste that does not fit changes nothing, and the clipboard is read only for a "
      "menu or a paste") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        move_to(editor, guid, 1.0f, 2.0f, 3.0f);
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        const math::vec2 position = label_at(TRANSFORM, row, "/position");
        const u64 revision = editor.context().revision();
        for (const std::string_view text : {"", "hello", "[1,2", "[1,2]", "true", R"({"x":1})", "[1,\"two\",3]"}) {
            CAPTURE(text);
            gClipboard = text;
            open_field_menu(editor, panel, scope, TRANSFORM, row, "/position");
            CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
            close_menu(editor, panel, scope);
            shift_click(editor, panel, scope, position, ImGuiMouseButton_Left);
            CHECK(editor.context().revision() == revision);
        }
        // Four zeros are no rotation, as component.set says.
        gClipboard = "[0,0,0,0]";
        shift_click(editor, panel, scope, label_at(TRANSFORM, row, "/rotation"), ImGuiMouseButton_Left);
        CHECK(editor.context().revision() == revision);
        // Neither a drawn row, nor a copy, nor a plain click reads it.
        gClipboardReads = 0;
        draw(editor, panel, scope);
        shift_click(editor, panel, scope, position, ImGuiMouseButton_Right);
        CHECK(gClipboardReads == 0);
        CHECK(same_json_value(clipboard_json().root(), core::json::array({1, 2, 3}).root()));
        CHECK(menu_item(COPY_FIELD_NAME_ITEM) == nullptr);
        gClipboard = "[4,5,6]";
        open_field_menu(editor, panel, scope, TRANSFORM, row, "/position");
        CHECK(gClipboardReads == 1);
        draw(editor, panel, scope);
        CHECK(gClipboardReads == 1);
        close_menu(editor, panel, scope);
    }

    TEST_CASE("inspector_panel - #430 Shift+right click copies a row's value and Shift+click pastes it, on its fields "
      "too, and in play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        move_to(editor, guid, 1.0f, 2.0f, 3.0f);
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        shift_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/position", 1)), ImGuiMouseButton_Right);
        CHECK(same_json_value(clipboard_json().root(), core::json::array({1, 2, 3}).root()));
        // The whole value, wherever on the row: over a number field, which then edits no text.
        shift_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/scale", 2)), ImGuiMouseButton_Left);
        const core::json::document pasted = core::json::document::parse("[1,2,3]").value();
        CHECK(same_json_value(value_of(editor, guid, "transform.scale").root(), pasted.root()));
        CHECK_FALSE(ImGui::GetIO().WantTextInput);
        (void) editor.ok("history.undo");
        CHECK(value_of(editor, guid, "transform.scale").root()[2].as_f64() == 1.0);
        // In play it is an edit of the running game, which Stop takes back.
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        shift_click(
          editor,
          panel,
          scope,
          label_at(TRANSFORM, kit::widget_kind::PROPERTY_ROW, "/scale"),
          ImGuiMouseButton_Left
        );
        CHECK(same_json_value(value_of(editor, guid, "transform.scale").root(), pasted.root()));
        (void) editor.ok("play.stop");
        CHECK(value_of(editor, guid, "transform.scale").root()[2].as_f64() == 1.0);
    }

    TEST_CASE("inspector_panel - #430 the Layer row resets and pastes a layer, one past the last does not fit") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        capture_clipboard();
        const auto layer = [&]() {
            scene::scene &scene = editor.context().scene();
            return static_cast<u32>(scene.layer_of(scene.find_guid(uuid_of(guid))));
        };
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        open_field_menu(editor, panel, scope, ENTITY_SECTION, row, inspector_panel::LAYER_KEY);
        CHECK_FALSE(can_choose(RESET_VALUE_ITEM));
        close_menu(editor, panel, scope);
        for (const std::string_view text : {"32", "-1", "1.5", "\"UI\""}) {
            CAPTURE(text);
            gClipboard = text;
            open_field_menu(editor, panel, scope, ENTITY_SECTION, row, inspector_panel::LAYER_KEY);
            CHECK_FALSE(can_choose(PASTE_VALUE_ITEM));
            close_menu(editor, panel, scope);
        }
        gClipboard = "3";
        open_field_menu(editor, panel, scope, ENTITY_SECTION, row, inspector_panel::LAYER_KEY);
        click_menu_item(editor, panel, scope, PASTE_VALUE_ITEM);
        CHECK(layer() == 3);
        gClipboard.clear();
        shift_click(
          editor,
          panel,
          scope,
          label_at(ENTITY_SECTION, row, inspector_panel::LAYER_KEY),
          ImGuiMouseButton_Right
        );
        CHECK(gClipboard == "3");
        open_field_menu(editor, panel, scope, ENTITY_SECTION, row, inspector_panel::LAYER_KEY);
        REQUIRE(can_choose(RESET_VALUE_ITEM));
        click_menu_item(editor, panel, scope, RESET_VALUE_ITEM);
        CHECK(layer() == 0);
        (void) editor.ok("history.undo");
        CHECK(layer() == 3);
    }

    TEST_CASE("inspector_panel - Show As overrides a live default until the current default is chosen") {
        editor_test::headless_editor editor = {};
        const auto guid = select_lamp(editor);
        (void) editor.ok("scene.save");
        editor.context().set_keeps_column_widths(true);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view KEY = "test.inspector_lamp.colour";
        const auto before = value_of(editor, guid, KEY);
        const usize entries = editor.context().undo().size();
        const auto choose = [&](std::string_view form) {
            open_field_menu(editor, panel, scope, LAMP, kit::widget_kind::PROPERTY_ROW, "/colour");
            open_form_menu(editor, panel, scope, "Show As");
            click_menu_item(editor, panel, scope, form);
            draw(editor, panel, scope);
        };
        CHECK(text_of(number_in(LAMP, "/colour", 0)) == "0.25");
        (void) editor.ok("editor.preferences.set", core::json::object({
          {"colourForm", "rgba255"}, {"rotationForm", "quaternion"}
        }));
        draw(editor, panel, scope);
        CHECK(text_of(number_in(LAMP, "/colour", 0)) == "64");
        CHECK(text_of(number_in(TRANSFORM, "/rotation", 3)) == "1");
        choose("hex");
        const auto hex = [] {
            const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(LAMP, "/colour"));
            return text_of(CONJURE_REQUIRE_NOT_NULL(inside(kit::widget_kind::TEXT_FIELD, row.bounds)));
        };
        CHECK(hex() == "#4080bf");
        const auto saved = load_user_settings(editor.user_config_directory()).settings;
        REQUIRE(saved.valueForms.contains(KEY));
        CHECK(saved.valueForms.find(KEY)->second == "hex");
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "integer"}}));
        draw(editor, panel, scope);
        CHECK(hex() == "#4080bf");
        choose("integer");
        CHECK(text_of(number_in(LAMP, "/colour", 0)) == std::to_string(0x4080bfu));
        CHECK_FALSE(load_user_settings(editor.user_config_directory()).settings.valueForms.contains(KEY));
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba"}}));
        draw(editor, panel, scope);
        CHECK(text_of(number_in(LAMP, "/colour", 0)) == "0.25");
        CHECK(same_json_value(value_of(editor, guid, KEY).root(), before.root()));
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("inspector_panel - Copy As has all five forms on the preview and the label without editing") {
        editor_test::headless_editor editor = {};
        const auto guid = select_lamp(editor);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        capture_clipboard();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto entries = editor.context().undo().size();
        const auto original = value_of(editor, guid, "test.inspector_lamp.colour");
        struct choice {
            std::string_view id;
            std::string_view label;
            std::string_view copy;
        };
        constexpr std::array<choice, 5> FORMS = {{
          {"rgba", "RGBA (0-1)", "rgba(0.25, 0.5, 0.75)"},
          {"rgba255", "RGBA (0-255)", "rgba255(64, 128, 191)"},
          {"hsva", "HSVA", "hsva("},
          {"hex", "Hex", "#4080bf"},
          {"integer", "Integer", "4227263"},
        }};
        for (const bool preview : {false, true}) {
            CAPTURE(preview);
            for (const auto &item : FORMS) {
                CAPTURE(item.id);
                if (preview) {
                    const auto &row = CONJURE_REQUIRE_NOT_NULL(row_in(LAMP, "/colour"));
                    const auto *chip = inside(kit::widget_kind::COLOUR_SWATCH, row.bounds);
                    right_click(editor, panel, scope, centre_of(CONJURE_REQUIRE_NOT_NULL(chip)));
                } else {
                    open_field_menu(editor, panel, scope, LAMP, kit::widget_kind::PROPERTY_ROW, "/colour");
                }
                REQUIRE(record().find("Show As") != nullptr);
                open_form_menu(editor, panel, scope, "Copy As");
                CHECK(text_of(CONJURE_REQUIRE_NOT_NULL(menu_item(item.id))) == item.label);
                gClipboard.clear();
                click_menu_item(editor, panel, scope, item.id);
                if (item.id == "hsva") {
                    CHECK(gClipboard.starts_with(item.copy));
                    CHECK(gClipboard.ends_with(", 75)"));
                } else {
                    CHECK(gClipboard == item.copy);
                }
            }
        }
        CHECK(same_json_value(value_of(editor, guid, "test.inspector_lamp.colour").root(), original.root()));
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().user_settings().valueForms.empty());
    }

    TEST_CASE("inspector_panel - Paste validates colour units and Play restores the edit-time colour") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Door");
        constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
        constexpr std::string_view PATH = "conjure.renderer.mesh_renderer.colour";
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", MESH}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        capture_clipboard();
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto open = [&](std::string_view text) {
            gClipboard = text;
            open_field_menu(editor, panel, scope, MESH, kit::widget_kind::PROPERTY_ROW, "/colour");
        };
        const auto colour = [&] { return value_of(editor, guid, PATH); };
        const auto white = colour();
        const usize entries = editor.context().undo().size();
        open("hsva(0, 100, 101, 50)");
        CHECK_FALSE(can_choose("Paste"));
        close_menu(editor, panel, scope);
        open("4294967296");
        CHECK_FALSE(can_choose("Paste"));
        close_menu(editor, panel, scope);
        CHECK(editor.context().undo().size() == entries);
        open("hsva(120, 100, 100, 50)");
        REQUIRE(can_choose("Paste"));
        click_menu_item(editor, panel, scope, "Paste");
        const auto green = colour();
        REQUIRE(green.root().size() == 4);
        CHECK(green.root()[0].as_f32() == 0.0f);
        CHECK(green.root()[1].as_f32() == 1.0f);
        CHECK(green.root()[2].as_f32() == 0.0f);
        CHECK(green.root()[3].as_f32() == 0.5f);
        CHECK(editor.context().undo().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(same_json_value(colour().root(), white.root()));
        (void) editor.ok("history.redo");
        CHECK(same_json_value(colour().root(), green.root()));
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        open("#ff0000");
        REQUIRE(can_choose("Paste"));
        click_menu_item(editor, panel, scope, "Paste");
        CHECK(colour().root()[0].as_f32() == 1.0f);
        CHECK(colour().root()[1].as_f32() == 0.0f);
        CHECK(colour().root()[3].as_f32() == 0.5f);
        (void) editor.ok("play.stop");
        CHECK(same_json_value(colour().root(), green.root()));
        CHECK(editor.context().undo().size() == entries + 1);
    }

    TEST_CASE("inspector_panel - a byte drag on the primary colour keeps other channels and undoes once") {
        editor_test::headless_editor editor = {};
        const auto guid = select_lamp(editor);
        const auto other = editor.create_entity("Other");
        constexpr std::string_view PATH = "test.inspector_lamp.colour";
        (void) editor.ok("component.add", core::json::object({{"entity", other}, {"type", LAMP}}));
        (void) editor.ok("component.set", core::json::object({
          {"entity", other}, {"path", PATH}, {"value", core::json::array({1.0, 0.0, 0.0})}
        }));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, guid})}}));
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba255"}}));
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto secondary = value_of(editor, other, PATH);
        const auto before = value_of(editor, guid, PATH);
        const usize entries = editor.context().undo().size();
        drag_number(editor, panel, scope, number_in(LAMP, "/colour", 0));
        const auto after = value_of(editor, guid, PATH);
        CHECK(after.root()[0].as_f32() > before.root()[0].as_f32());
        CHECK(after.root()[1].as_f32() == 0.5f);
        CHECK(after.root()[2].as_f32() == 0.75f);
        const auto otherAfter = value_of(editor, other, PATH);
        CHECK(otherAfter.root()[0].as_f32() == after.root()[0].as_f32());
        CHECK(otherAfter.root()[1].as_f32() == secondary.root()[1].as_f32());
        CHECK(otherAfter.root()[2].as_f32() == secondary.root()[2].as_f32());
        CHECK(editor.context().undo().size() == entries + 1);
        (void) editor.ok("history.undo");
        CHECK(same_json_value(value_of(editor, guid, PATH).root(), before.root()));
        CHECK(same_json_value(value_of(editor, other, PATH).root(), secondary.root()));
        (void) editor.ok("history.redo");
        CHECK(same_json_value(value_of(editor, guid, PATH).root(), after.root()));
        CHECK(same_json_value(value_of(editor, other, PATH).root(), otherAfter.root()));
    }

    TEST_CASE("inspector_panel - #430 a rotation shows as a quaternion once chosen, for every entity, and the scene is "
      "not touched") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        (void) editor.ok("scene.save");
        select(editor, first);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        editor.context().set_keeps_column_widths(true);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view KEY = "conjure.scene.local_transform.rotation";
        const kit::widget_kind row = kit::widget_kind::PROPERTY_ROW;
        const auto fields = []() {
            const kit::record_item *found = row_in(TRANSFORM, "/rotation");
            REQUIRE(found != nullptr);
            usize count = 0;
            while (inside(kit::widget_kind::NUMBER_FIELD, found->bounds, count) != nullptr) {
                ++count;
            }
            return count;
        };
        CHECK(fields() == 3);
        // Of these two rows only Rotation offers Show As. Both choices stay in the submenu.
        open_field_menu(editor, panel, scope, TRANSFORM, row, "/position");
        CHECK(record().find("Show As") == nullptr);
        close_menu(editor, panel, scope);
        open_field_menu(editor, panel, scope, TRANSFORM, row, "/rotation");
        open_form_menu(editor, panel, scope, "Show As");
        CHECK(text_of(CONJURE_REQUIRE_NOT_NULL(menu_item("angles"))) == "Angles");
        CHECK(text_of(CONJURE_REQUIRE_NOT_NULL(menu_item("quaternion"))) == "Quaternion");
        click_menu_item(editor, panel, scope, "quaternion");
        draw(editor, panel, scope);
        CHECK(fields() == 4);
        CHECK(text_of(number_in(TRANSFORM, "/rotation", 3)) == "1");
        select(editor, second);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(fields() == 4);
        CHECK_FALSE(editor.context().scene_dirty());
        const std::filesystem::path &config = editor.context().user_config_directory();
        const editor_user_settings saved = load_user_settings(config).settings;
        REQUIRE(saved.valueForms.contains(KEY));
        CHECK(saved.valueForms.find(KEY)->second == VALUE_FORM_QUATERNION);
        // Back to its angles: the choice is forgotten.
        open_field_menu(editor, panel, scope, TRANSFORM, row, "/rotation");
        open_form_menu(editor, panel, scope, "Show As");
        click_menu_item(editor, panel, scope, "angles");
        draw(editor, panel, scope);
        CHECK(fields() == 3);
        CHECK(load_user_settings(config).settings.valueForms.empty());
    }

    TEST_CASE("inspector_panel - #430 a typed quaternion is stored as a unit one, four zeros are refused, and Escape "
      "gives a drag's start back") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        select(editor, guid);
        set_value_form(
          editor.context().user_settings(),
          "conjure.scene.local_transform.rotation",
          VALUE_FORM_QUATERNION
        );
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto stored = [&](usize part) {
            return value_of(editor, guid, "transform.rotation").root()[part].as_f64();
        };
        const u64 before = editor.context().revision();
        type_into(editor, panel, scope, number_in(TRANSFORM, "/rotation", 3).id, "0");
        CHECK(editor.context().revision() == before);
        CHECK(stored(3) == 1.0);
        CHECK(text_of(number_in(TRANSFORM, "/rotation", 3)) == "1");
        type_into(editor, panel, scope, number_in(TRANSFORM, "/rotation", 0).id, "1");
        const f64 half = std::sqrt(0.5);
        CHECK(stored(0) == doctest::Approx(half));
        CHECK(stored(3) == doctest::Approx(half));
        CHECK(text_of(number_in(TRANSFORM, "/rotation", 0)) != "1");
        // One step.
        (void) editor.ok("history.undo");
        CHECK(stored(0) == 0.0);
        CHECK(stored(3) == 1.0);
        draw(editor, panel, scope);
        // While dragged, the field follows the pointer and the other three stand still; Escape puts all of it back.
        const math::vec2 from = centre_of(number_in(TRANSFORM, "/rotation", 1));
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(from.x, from.y);
        draw(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw(editor, panel, scope);
        for (const f32 moved : {20.0f, 40.0f, 60.0f}) {
            io.AddMousePosEvent(from.x + moved, from.y);
            draw(editor, panel, scope);
        }
        CHECK(stored(1) > 0.0);
        CHECK(stored(3) < 1.0);
        draw(editor, panel, scope);
        CHECK(text_of(number_in(TRANSFORM, "/rotation", 3)) == "1");
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(stored(1) == 0.0);
        CHECK(stored(3) == 1.0);
    }

    TEST_CASE("inspector_panel - Alt+click on Position's Y pins only position.y, the row shows the partial pin and Y "
      "alone the persist border, again unpins only Y, pinned again Stop keeps Y only and undo restores it") {
        // editor UX round 2, item 14e.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto borders = [&]() {
            std::array<bool, 3> persisted = {};
            for (usize k = 0; k < persisted.size(); ++k) {
                persisted[k] = number_in(TRANSFORM, "/position", k).line == kit::colour_token::PERSIST;
            }
            return persisted;
        };
        alt_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/position", 1)));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        CHECK(pins(editor)[0].path == std::string(POSITION_PATH) + ".y");
        CHECK(pins(editor)[0].pointer == "/position/1");
        // The row's status pin (PARTIAL), Y alone bordered.
        CHECK(row_pin(TRANSFORM, "/position") != 0);
        CHECK(borders() == std::array<bool, 3>{false, true, false});
        // Again on Y: only Y unpinned, the row back to OFF.
        alt_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/position", 1)));
        CHECK(pins(editor).empty());
        // The pointer is still on the row, which offers its pin (#420); it goes with the pointer.
        CHECK(row_pin(TRANSFORM, "/position") != 0);
        draw(editor, panel, scope);
        CHECK(row_pin(TRANSFORM, "/position") == 0);
        CHECK(borders() == std::array<bool, 3>{false, false, false});
        // Pinned again; Stop keeps Y only.
        alt_click(editor, panel, scope, centre_of(number_in(TRANSFORM, "/position", 1)));
        REQUIRE(pins(editor).size() == 1);
        move_to(editor, guid, 3.0f, 2.0f, 1.0f);
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(0.0f));
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(2.0f));
        CHECK(position_of(editor, guid).root()[2].as_f32() == doctest::Approx(0.0f));
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == entries + 1);
        CHECK(history.back()->label == "Persist from play (1)");
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(0.0f));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - Alt+click on one number of a script's vector field pins only that index, the row "
      "shows the partial pin and that number alone the persist border") {
        // editor UX round 2, items 14e and 14f: a script's list of two to four numbers pins by index
        // ("fields.dir[1]", pointer "/scripts/0/fields/dir/1").
        editor_test::headless_editor editor = {};
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_info type = {};
        type.fullName = "Game.Aimed";
        type.hash = scripting::script_name_hash(type.fullName);
        scripting::script_field_info dir = {};
        dir.name = "dir";
        dir.hash = scripting::script_name_hash(dir.name);
        dir.kind = scripting::script_field_kind::VEC3;
        dir.defaultValue = core::json::document::parse("[1.0, 2.0, 3.0]").value();
        type.fields.push_back(std::move(dir));
        type.sort_fields();
        scripting::script_class_registry &classes = runtime->classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Aimed"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        editor.pump(2);
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        constexpr std::string_view ROW = "/scripts/0/fields/dir";
        const auto borders = [&]() {
            std::array<bool, 3> persisted = {};
            for (usize k = 0; k < persisted.size(); ++k) {
                persisted[k] = number_in(SCRIPT_SECTION, ROW, k).line == kit::colour_token::PERSIST;
            }
            return persisted;
        };
        CHECK(row_pin(SCRIPT_SECTION, ROW) == 0);
        alt_click(editor, panel, scope, centre_of(number_in(SCRIPT_SECTION, ROW, 1)));
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::FIELD);
        CHECK(pins(editor)[0].path == std::string(SCRIPT) + ".scripts[0].fields.dir[1]");
        CHECK(pins(editor)[0].pointer == "/scripts/0/fields/dir/1");
        // The row's status pin (PARTIAL); the second number alone bordered, in this section alone.
        CHECK(row_pin(SCRIPT_SECTION, ROW) != 0);
        CHECK(borders() == std::array<bool, 3>{false, true, false});
        for (usize k = 0; k < 3; ++k) {
            CAPTURE(k);
            CHECK(number_in(TRANSFORM, "/position", k).line != kit::colour_token::PERSIST);
        }
        // Again: unpinned.
        alt_click(editor, panel, scope, centre_of(number_in(SCRIPT_SECTION, ROW, 1)));
        CHECK(pins(editor).empty());
        CHECK(borders() == std::array<bool, 3>{false, false, false});
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("inspector_panel - reveal_pin of the entity's own components: the name to the entity block, a prefab "
      "marker to its group in Advanced, else the Entity section's header") {
        // editor UX round 2, item 13a: the Entity section's pin makes component pins of the name and the prefab
        // markers, which the entity block and the Entity section show.
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        select(editor, root);
        const scene::scene &scene = editor.scene();
        REQUIRE(scene.world().has_raw(scene.find_guid(uuid_of(root)), scene.ids().prefabInstance));
        constexpr std::string_view PREFAB_INSTANCE = "conjure.scene.prefab_instance";
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        SUBCASE("the name: the entity block") {
            (void) editor.ok("play.persist", core::json::object({{"entity", root}, {"component", "name"}}));
            REQUIRE(pins(editor).size() == 1);
            REQUIRE(pins(editor)[0].component == NAME);
            panel.reveal_pin(pins(editor)[0]);
            draw(editor, panel, scope);
            const kit::record_item *block = record().find(inspector_panel::ENTITY_BLOCK_KEY);
            REQUIRE(block != nullptr);
            CHECK(panel.reveal().highlighted() == block->id);
        }
        SUBCASE("the prefab instance, Advanced off: the Entity section's header") {
            (void) editor.ok(
              "play.persist",
              core::json::object({{"entity", root}, {"component", std::string(PREFAB_INSTANCE)}})
            );
            REQUIRE(pins(editor).size() == 1);
            REQUIRE(pins(editor)[0].component == PREFAB_INSTANCE);
            panel.reveal_pin(pins(editor)[0]);
            CHECK(panel.reveal().section() == ENTITY_SECTION);
            draw(editor, panel, scope);
            REQUIRE(section_of(ENTITY_SECTION) != nullptr);
            CHECK(panel.reveal().highlighted() == section_of(ENTITY_SECTION)->id);
        }
        SUBCASE("the prefab instance, Advanced on: its group in the Entity section") {
            panel.set_advanced(true);
            draw(editor, panel, scope);
            (void) editor.ok(
              "play.persist",
              core::json::object({{"entity", root}, {"component", std::string(PREFAB_INSTANCE)}})
            );
            REQUIRE(pins(editor).size() == 1);
            panel.reveal_pin(pins(editor)[0]);
            CHECK(panel.reveal().section() == ENTITY_SECTION);
            draw(editor, panel, scope);
            draw(editor, panel, scope);
            const kit::record_item *group =
              in_section(ENTITY_SECTION, kit::widget_kind::PROPERTY_GROUP, PREFAB_INSTANCE);
            REQUIRE(group != nullptr);
            CHECK(panel.reveal().highlighted() == group->id);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("inspector_panel - a client's play.persist of transform.position.y shows as that component's pin and "
      "border") {
        // editor UX round 2, item 14f.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position.y"}}));
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        CHECK(row_pin(TRANSFORM, "/position") != 0);
        CHECK(number_in(TRANSFORM, "/position", 0).line != kit::colour_token::PERSIST);
        CHECK(number_in(TRANSFORM, "/position", 1).line == kit::colour_token::PERSIST);
        CHECK(number_in(TRANSFORM, "/position", 2).line != kit::colour_token::PERSIST);
        (void) editor.ok("play.stop");
    }

    /*-----------------------------------------------------------------------*/
    // The whole flow

    TEST_CASE("inspector_panel - a field pinned in the inspector during play is kept at stop as one undo entry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Thing");
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        const usize entries = editor.context().undo().entries().size();
        (void) editor.ok("play.start");
        draw(editor, panel, scope);
        // editor UX round 2, item 14d: the field pinned by an Alt + left click.
        alt_click_row(editor, panel, scope, TRANSFORM, "/position");
        REQUIRE(pins(editor).size() == 1);
        move_to(editor, guid, 3.0f, 2.0f, 1.0f);
        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(3.0f));
        CHECK(position_of(editor, guid).root()[1].as_f32() == doctest::Approx(2.0f));
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == entries + 1);
        CHECK(history.back()->label == "Persist from play (1)");
        (void) editor.ok("history.undo");
        CHECK(position_of(editor, guid).root()[0].as_f32() == doctest::Approx(0.0f));
        draw(editor, panel, scope);
        CHECK(panel.fields_marked() == 0);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_panel - an arrow key moves a value on the track of a very broad range") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Broad", {
          {"single", kind::FLOAT, "50000000"},
          {"wide", kind::DOUBLE, "50000000"},
          {"usual", kind::FLOAT, "2500"},
        });
        for (const usize field : {usize{0}, usize{1}}) {
            type.fields[field].meta = core::json::object({{"min", 0}, {"max", 100000000}});
        }
        type.fields[2].meta = core::json::object({{"min", 0}, {"max", 5000}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Broad");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Broad"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        const auto step = [&](std::string_view name) {
            const auto row = std::string("/scripts/0/fields/").append(name);
            const u32 id = number_in(SCRIPT_SECTION, row, 0).id;
            ImGui::GetCurrentContext()->NavId = id;
            for (const bool down : {true, false}) {
                kit_test::key(ImGuiKey_RightArrow, down);
                draw(editor, panel, scope);
            }
            draw(editor, panel, scope);
            return own_fields(editor, guid).root()[name].as_f64();
        };
        CHECK(step("single") == doctest::Approx(50001000.0).epsilon(1e-6));
        CHECK(step("wide") == doctest::Approx(50001000.0).epsilon(1e-6));
        CHECK(step("usual") == doctest::Approx(2500.05).epsilon(1e-7));
    }

    TEST_CASE("inspector_panel - scripts that load under a held knob leave its value alone, and it stays one edit") {
        using kind = scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        auto type = declared_class("Game.Edge", {{"share", kind::DOUBLE, "0"}, {"single", kind::DOUBLE, "5"}});
        type.fields[0].meta = core::json::object({{"min", 0}, {"max", 1}});
        type.fields[1].meta = core::json::object({{"min", 5}, {"max", 5}});
        load_script_classes(editor, {type});
        const std::string guid = editor.create_entity("Edge");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Edge"}}));
        select(editor, guid);
        property_drawer_registry drawers = {};
        inspector_panel panel(drawers);
        imgui_frame_scope scope(display());
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        draw(editor, panel, scope);
        // A field's track runs from 60 px after its left edge to 10 px before its right one.
        const auto point = [&](std::string_view name, f32 share, bool down) {
            const auto row = std::string("/scripts/0/fields/").append(name);
            const kit::rect bounds = number_in(SCRIPT_SECTION, row, 0).bounds;
            const f32 x = bounds.min.x + 60.0f + (bounds.width() - 70.0f) * share;
            ImGui::GetIO().AddMousePosEvent(x, bounds.centre().y);
            draw(editor, panel, scope);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            draw(editor, panel, scope);
        };
        const auto value = [&](std::string_view name) {
            return own_fields(editor, guid).root()[name].as_f64();
        };
        const auto before = editor.context().undo().size();
        point("share", 0.2f, true);
        point("share", 0.6f, true);
        const f64 held = value("share");
        CHECK(held == doctest::Approx(0.6).epsilon(0.02));
        SUBCASE("with a lower limit than the value") {
            type.fields[0].meta = core::json::object({{"min", 0}, {"max", 0.5}});
            load_script_classes(editor, {type});
            draw(editor, panel, scope);
            CHECK(value("share") == held);
            point("share", 0.4f, true);
            CHECK(value("share") == doctest::Approx(0.2).epsilon(0.03));
            point("share", 0.4f, false);
        }
        SUBCASE("without the range") {
            type.fields[0].meta = core::json::document::object();
            load_script_classes(editor, {type});
            draw(editor, panel, scope);
            CHECK(value("share") == held);
            point("share", 0.6f, false);
            CHECK(value("share") == held);
        }
        CHECK_FALSE(kit::current()->edits().holds_value());
        CHECK(editor.context().undo().size() == before + 1);
        // Two equal limits are no range: the value is as free as one without the attribute.
        point("single", 0.3f, true);
        point("single", 0.9f, true);
        point("single", 0.9f, false);
        CHECK(value("single") > 5.5);
    }
#endif
}
