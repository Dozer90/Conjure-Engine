#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/kit/widget_look.h"
#include "editor/ui/ui_common.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/theme_applier.h"
#include "conjure/editor/user_settings.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// theme_editor_panel.h: the Theme editor of docs/design/04_editor.md 3.15 drawn with the widget kit (04b 3.16.11,
// phase 4): the list, the tool row, the property grid of a theme's values (every token row, the colour picker, the
// gradient stops, fonts and metrics), working copies, the live preview, save, delete with its dialog, import and export
// through the theme commands, and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    [[nodiscard]] const theme &builtin(std::string_view name) {
        const theme *found = find_builtin_theme(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    [[nodiscard]] bool same(const ImVec4 &left, const ImVec4 &right) noexcept {
        return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
    }

    /// <summary>
    /// A theme colour as the float colour ImGui's style holds it.
    /// </summary>
    [[nodiscard]] ImVec4 as_imvec4(const theme_colour &colour) noexcept {
        return ImVec4(
          static_cast<f32>(colour.r) / 255.0f,
          static_cast<f32>(colour.g) / 255.0f,
          static_cast<f32>(colour.b) / 255.0f,
          static_cast<f32>(colour.a) / 255.0f
        );
    }

    [[nodiscard]] ImVec4 window_colour() {
        return ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    }

    void draw_frame(editor_test::headless_editor &editor, editor_layer &layer, imgui_frame_scope &scope) {
        scope.begin_frame();
        layer.on_update(editor.context().engine_context());
        layer.on_imgui(editor.context().engine_context());
        scope.end_frame();
        layer.on_frame_end(editor.context().engine_context());
    }

    /// <summary>
    /// The Theme editor of an attached layer's workspace, opened.
    /// </summary>
    [[nodiscard]] theme_editor_panel &open_theme_editor(editor_layer &layer) {
        REQUIRE(layer.workspace() != nullptr);
        REQUIRE(layer.workspace()->open_panel(theme_editor_panel::REGISTRY_NAME));
        theme_editor_panel *panel = dynamic_cast<theme_editor_panel *>(
          layer.workspace()->find_panel(theme_editor_panel::REGISTRY_NAME)
        );
        REQUIRE(panel != nullptr);
        return *panel;
    }

    /// <summary>
    /// The vertices in exactly this colour that the window known by 'id' ("###theme_editor") and the child windows
    /// inside it drew last frame. A workspace panel's window name is spelt by the dock chrome and changes with its
    /// tab's width, while a child window keeps the name it was made with, so both are found by identity, not by name.
    /// </summary>
    [[nodiscard]] usize vertices_of_window(const char *id, ImU32 colour) {
        const ImGuiWindow *window = ImGui::FindWindowByName(id);
        REQUIRE(window != nullptr);
        usize count = 0;
        for (const ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            const ImGuiWindow *ancestor = candidate;
            while (ancestor != nullptr && ancestor != window) {
                ancestor = (ancestor->Flags & ImGuiWindowFlags_ChildWindow) != 0 ? ancestor->ParentWindow : nullptr;
            }
            if (ancestor == nullptr || candidate->DrawList == nullptr) {
                continue;
            }
            for (const ImDrawVert &vertex : candidate->DrawList->VtxBuffer) {
                count += vertex.col == colour ? 1 : 0;
            }
        }
        return count;
    }

    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, editor_ui_test::PANEL_SIZE.
    /// </summary>
    void draw(editor_test::headless_editor &editor, theme_editor_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(editor_ui_test::PANEL_SIZE, ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      int count
    ) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The texts a settled kit frame of the panel drew (the frame record's, one per widget, joined by single spaces, so
    /// a note wrapped over several lines reads whole): what the panel shows where it is visible. A widget clipped out
    /// of the window draws, and so records, no text.
    /// </summary>
    [[nodiscard]] std::string shown(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope
    ) {
        frames(editor, panel, scope, 2);
        std::string text = {};
        for (const kit::record_item &each : record().items()) {
            text += record().text_of(each);
            text += ' ';
        }
        return text;
    }

    /// <summary>
    /// The last frame's item keyed 'key' (the first one); nullptr when none was drawn.
    /// </summary>
    [[nodiscard]] const kit::record_item *item(std::string_view key) {
        return record().find(key);
    }

    /// <summary>
    /// The first item of 'kind' drawn after the property row (or group, or section) keyed 'rowKey'; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *item_after(std::string_view rowKey, kit::widget_kind kind) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            const bool container = items[index].kind == kit::widget_kind::PROPERTY_ROW ||
              items[index].kind == kit::widget_kind::PROPERTY_GROUP || items[index].kind == kit::widget_kind::SECTION;
            if (!container || record().key_of(items[index]) != rowKey) {
                continue;
            }
            for (usize next = index + 1; next < items.size(); ++next) {
                if (items[next].kind == kind) {
                    return &items[next];
                }
            }
        }
        return nullptr;
    }

    /// <summary>
    /// Presses a recorded control by id (keyboard navigation's way): activated now, pressed in the next frame.
    /// </summary>
    void press(editor_test::headless_editor &editor, theme_editor_panel &panel, imgui_frame_scope &scope, u32 id) {
        REQUIRE(id != 0);
        ImGui::ActivateItemByID(id);
        frames(editor, panel, scope, 2);
    }

    void press(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        const kit::record_item *found = item(key);
        REQUIRE(found != nullptr);
        press(editor, panel, scope, found->id);
    }

    /// <summary>
    /// Types 'text' into the text or number field of id 'id' over its whole text (activated from the keyboard, the
    /// field selects it) and commits it with Enter.
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      u32 id,
      const char *text
    ) {
        REQUIRE(id != 0);
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        kit_test::type_text(text);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        frames(editor, panel, scope, 2);
    }

    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin of 'size'.
    /// </summary>
    void draw_sized(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      const ImVec2 &size
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(size, ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// The first item of 'kind' keyed 'key' drawn after the property row, group or section keyed 'containerKey';
    /// nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *keyed_after(
      std::string_view containerKey,
      kit::widget_kind kind,
      std::string_view key
    ) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            const bool container = items[index].kind == kit::widget_kind::PROPERTY_ROW ||
              items[index].kind == kit::widget_kind::PROPERTY_GROUP || items[index].kind == kit::widget_kind::SECTION;
            if (!container || record().key_of(items[index]) != containerKey) {
                continue;
            }
            for (usize next = index + 1; next < items.size(); ++next) {
                if (items[next].kind == kind && record().key_of(items[next]) == key) {
                    return &items[next];
                }
            }
        }
        return nullptr;
    }

    /// <summary>
    /// Opens the dropdown drawn first after the group or row keyed 'containerKey' and chooses its option 'option'.
    /// </summary>
    void choose(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      std::string_view containerKey,
      std::string_view option
    ) {
        frames(editor, panel, scope, 2);
        const kit::record_item *dropdown = item_after(containerKey, kit::widget_kind::DROPDOWN);
        REQUIRE_MESSAGE(dropdown != nullptr, containerKey);
        press(editor, panel, scope, dropdown->id);
        u32 chosen = 0;
        for (const kit::record_item &each : record().items()) {
            if (each.kind == kit::widget_kind::LIST_ROW && record().text_of(each) == option) {
                chosen = each.id;
            }
        }
        REQUIRE_MESSAGE(chosen != 0, option);
        press(editor, panel, scope, chosen);
    }

    /// <summary>
    /// Opens the picker of the swatch drawn first after the row keyed 'rowKey' and types 'hex' into its hex field.
    /// </summary>
    void type_hex(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      std::string_view rowKey,
      const char *hex
    ) {
        frames(editor, panel, scope, 2);
        const kit::record_item *swatch = item_after(rowKey, kit::widget_kind::COLOUR_SWATCH);
        REQUIRE_MESSAGE(swatch != nullptr, rowKey);
        press(editor, panel, scope, swatch->id);
        const kit::record_item *field = item("##hex");
        REQUIRE_MESSAGE(field != nullptr, rowKey);
        type_into(editor, panel, scope, field->id, hex);
        // The picker's popup closes with Escape, which keeps the colour typed (one edit) only before it closes: a
        // click outside closes it keeping the colour.
        scope.set_mouse(math::vec2(5.0f, 1390.0f), false);
        frames(editor, panel, scope, 1);
        scope.set_mouse(math::vec2(5.0f, 1390.0f), true);
        frames(editor, panel, scope, 1);
        scope.set_mouse(math::vec2(5.0f, 1390.0f), false);
        frames(editor, panel, scope, 2);
    }

    /// <summary>
    /// Closes (or opens) the grid's section keyed 'key' with a press on its header.
    /// </summary>
    void toggle_section(
      editor_test::headless_editor &editor,
      theme_editor_panel &panel,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        const kit::record_item *header = item(key);
        REQUIRE(header != nullptr);
        REQUIRE(header->kind == kit::widget_kind::SECTION);
        press(editor, panel, scope, header->id);
    }
}

TEST_SUITE("editor/ui/panels/theme_editor_panel") {

    TEST_CASE("theme_editor_panel - constructs closed, titled Themes, with no working copy") {
        theme_editor_panel panel = {};
        CHECK(panel.title() == "Themes");
        CHECK_FALSE(panel.is_open());
        CHECK_FALSE(panel.working().has_value());
        CHECK(panel.problems().empty());
        CHECK_FALSE(panel.unsaved());
        CHECK(std::string_view(theme_editor_panel::REGISTRY_NAME) == "theme_editor");
    }

    TEST_CASE("theme_editor_panel - is registered closed and opens from the workspace") {
        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        const panel_descriptor *descriptor = workspace.panels().find(theme_editor_panel::REGISTRY_NAME);
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->title == "Themes");
        CHECK_FALSE(descriptor->openByDefault);
        CHECK(workspace.find_panel(theme_editor_panel::REGISTRY_NAME) == nullptr);
        REQUIRE(workspace.open_panel(theme_editor_panel::REGISTRY_NAME));
        editor_panel *panel = workspace.find_panel(theme_editor_panel::REGISTRY_NAME);
        REQUIRE(panel != nullptr);
        CHECK(panel->is_open());
        CHECK(panel->window_name() == "Themes###theme_editor");
    }

    TEST_CASE("theme_editor_panel - copy_name finds a free name within the length limit") {
        theme_library library = {};
        CHECK(theme_editor_panel::copy_name(library, "Midnight") == "Midnight copy");
        const std::string longName(MAX_THEME_NAME_LENGTH, 'n');
        const std::string copy = theme_editor_panel::copy_name(library, longName);
        CHECK(copy.size() <= MAX_THEME_NAME_LENGTH);
        CHECK(copy.ends_with(" copy"));
        // A name cut inside a character backs off to the character's start; the result stays valid UTF-8.
        std::string accented(MAX_THEME_NAME_LENGTH - 6, 'a');
        accented += "\xC3\xA9\xC3\xA9";
        const std::string cut = theme_editor_panel::copy_name(library, accented);
        CHECK(cut.size() <= MAX_THEME_NAME_LENGTH);
        theme named = builtin("Midnight");
        named.name = cut;
        CHECK(validate_theme(named).empty());
    }

    TEST_CASE("theme_editor_panel - role_may_be_translucent matches the ALPHA rule") {
        for (const theme_colour_role &role : theme_colour_roles()) {
            CAPTURE(role.name);
            theme value = builtin("Midnight");
            (value.colours.*(role.member)).a = 128;
            bool alphaProblem = false;
            for (const theme_problem &problem : validate_theme(value)) {
                const bool ofRole = problem.path == "colours." + std::string(role.name);
                alphaProblem |= problem.rule == theme_rule::ALPHA && ofRole;
            }
            CHECK(theme_editor_panel::role_may_be_translucent(role.name) == !alphaProblem);
        }
        CHECK_FALSE(theme_editor_panel::role_may_be_translucent("no_such_role"));
    }

    TEST_CASE("theme_editor_panel - duplicate, save, set active and delete go through the theme commands") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel panel = {};
        editor.clear_events();

        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "deep ocean"));
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Deep Ocean copy");
        CHECK(panel.working()->colours == builtin("Deep Ocean").colours);
        CHECK(panel.unsaved());
        CHECK(panel.problems().empty());

        const core::result<std::string> saved = panel.save(editor.context());
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value() == "Deep Ocean copy");
        CHECK_FALSE(panel.unsaved());
        const theme_entry *entry = editor.context().themes().find("Deep Ocean copy");
        REQUIRE(entry != nullptr);
        CHECK_FALSE(entry->builtIn);
        CHECK(std::filesystem::is_regular_file(editor.user_config_directory() / "themes" / entry->fileName));
        CHECK(panel.message().find("Saved Deep Ocean copy") != std::string::npos);

        CONJURE_REQUIRE_OK(panel.set_active(editor.context(), "Deep Ocean copy"));
        CHECK(editor.context().themes().active().name == "Deep Ocean copy");
        CHECK(editor.context().user_settings().activeTheme == "Deep Ocean copy");
        CHECK(editor.saw_event("theme.changed"));

        // A second copy of the same theme takes the next free name.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Deep Ocean"));
        CHECK(panel.working()->name == "Deep Ocean copy 2");
        panel.discard(editor.context());

        CONJURE_REQUIRE_OK(panel.remove(editor.context(), "Deep Ocean copy"));
        CHECK(editor.context().themes().find("Deep Ocean copy") == nullptr);
        CHECK(editor.context().themes().active().name == "Midnight");
        // Built-ins are read-only; an unknown theme is no theme.
        CHECK_FALSE(panel.remove(editor.context(), "Midnight").has_value());
        CHECK_FALSE(panel.last_problem().empty());
        CHECK_FALSE(panel.duplicate(editor.context(), "No such theme").has_value());
        CHECK_FALSE(panel.set_active(editor.context(), "No such theme").has_value());
        layer.on_detach(editor.context().engine_context());
        // Without the windowed UI, choosing a theme is not available; saving still is.
        CHECK_FALSE(panel.set_active(editor.context(), "Autumn").has_value());
        CHECK(panel.last_problem().find("no workspace") != std::string::npos);
    }

    TEST_CASE("theme_editor_panel - editing a built-in edits a copy, editing a user theme keeps its name") {
        editor_test::headless_editor editor = {};
        theme_editor_panel panel = {};
        panel.select(editor.context(), "Autumn");
        theme changed = builtin("Autumn");
        changed.metrics.rounding = 2.0f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), changed));
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Autumn copy");
        CHECK(panel.working()->metrics.rounding == 2.0f);
        CHECK(panel.unsaved());
        // The built-in itself is unchanged.
        CHECK(builtin("Autumn").metrics.rounding != 2.0f);
        CONJURE_REQUIRE_OK(panel.save(editor.context()));

        // Editing the saved user theme replaces its file.
        panel.discard(editor.context());
        panel.select(editor.context(), "Autumn copy");
        const theme_entry *entry = editor.context().themes().find("Autumn copy");
        REQUIRE(entry != nullptr);
        const std::string fileName = entry->fileName;
        CONJURE_REQUIRE_OK(panel.start_editing(editor.context(), "Autumn copy"));
        CHECK(panel.working()->name == "Autumn copy");
        CHECK_FALSE(panel.unsaved());
        theme edited = *panel.working();
        edited.metrics.rounding = 9.0f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), edited));
        CHECK(panel.unsaved());
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        entry = editor.context().themes().find("Autumn copy");
        REQUIRE(entry != nullptr);
        CHECK(entry->fileName == fileName);
        CHECK(entry->value.metrics.rounding == 9.0f);
    }

    TEST_CASE("theme_editor_panel - a working copy that breaks a rule shows its problems and is not saved") {
        editor_test::headless_editor editor = {};
        theme_editor_panel panel = {};
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        REQUIRE_FALSE(panel.problems().empty());
        bool contrast = false;
        for (const theme_problem &problem : panel.problems()) {
            contrast |= problem.rule == theme_rule::CONTRAST && problem.path.starts_with("colours.text");
        }
        CHECK(contrast);
        editor.log().clear();
        CHECK_FALSE(panel.save(editor.context()).has_value());
        CHECK(panel.last_problem().find("args.theme.colours.text") != std::string::npos);
        CHECK(editor.context().themes().find("Midnight copy") == nullptr);
        // Without a working copy there is nothing to save.
        panel.discard(editor.context());
        CHECK_FALSE(panel.working().has_value());
        CONJURE_CHECK_ERROR(panel.save(editor.context()), core::error_code::INVALID_STATE);
    }

    TEST_CASE("theme_editor_panel - previews the working copy on the whole editor and restores the theme on discard") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        const ImVec4 midnight = as_imvec4(builtin("Midnight").colours.panel);
        const ImVec4 aurora = as_imvec4(builtin("Aurora").colours.panel);
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), midnight));

        theme_editor_panel &panel = open_theme_editor(layer);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        CHECK(layer.themes().previewing());
        CHECK(support::shown_theme(editor.context()).name == "Aurora copy");
        CHECK(&support::theme_roles(editor.context()) == &layer.themes().preview()->colours);
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), aurora));
        // The library's active theme did not change: only the editor's look.
        CHECK(editor.context().themes().active().name == "Midnight");

        // A change that breaks a rule is not previewed: the last valid version stays.
        theme unreadable = *panel.working();
        unreadable.colours.panel = unreadable.colours.text;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), aurora));
        // A valid change is.
        theme warmer = *panel.working();
        warmer.colours = builtin("Autumn").colours;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), warmer));
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), as_imvec4(builtin("Autumn").colours.panel)));

        panel.discard(editor.context());
        CHECK_FALSE(layer.themes().previewing());
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), midnight));
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("theme_editor_panel - every colour is the kit's swatch and picker, every gradient its stop editor") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel &panel = open_theme_editor(layer);
        // Aurora: its chrome fills but the toolbar are gradients.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        const kit::frame_record &record = layer.kit().record();
        // Each role records its number row followed by a preview in that row's scope.
        const auto items = record.items();
        const auto roles = theme_colour_roles();
        usize seen = 0;
        const kit::record_item *first = nullptr;
        for (usize i = 0; i < items.size(); ++i) {
            if (items[i].kind != kit::widget_kind::VECTOR_FIELD || record.key_of(items[i]) != "role") {
                continue;
            }
            REQUIRE(seen < roles.size());
            const auto name = roles[seen].name;
            CAPTURE(name);
            const usize count = theme_editor_panel::role_may_be_translucent(name) ? 4 : 3;
            REQUIRE(i + count + 1 < items.size());
            for (usize channel = 1; channel <= count; ++channel) {
                CHECK(items[i + channel].kind == kit::widget_kind::NUMBER_FIELD);
            }
            const auto &preview = items[i + count + 1];
            REQUIRE(preview.kind == kit::widget_kind::COLOUR_SWATCH);
            CHECK(record.key_of(preview) == kit::COLOUR_FIELD_SWATCH_KEY);
            if (first == nullptr) {
                first = &preview;
            }
            ++seen;
        }
        CHECK(seen == roles.size());
        // A stop editor per chrome fill that is a gradient, none for a flat one.
        const theme &value = *panel.working();
        const std::array<const theme_fill *, 4> fills = {
            &value.chrome.title, &value.chrome.toolbar, &value.chrome.status, &value.chrome.viewportBackdrop,
        };
        usize gradients = 0;
        usize stops = 0;
        for (const theme_fill *fill : fills) {
            if (fill->kind != theme_fill_kind::FLAT) {
                ++gradients;
                stops += fill->stops.size();
            }
        }
        REQUIRE(gradients == 3);
        CHECK(record.count(kit::widget_kind::GRADIENT) == gradients);
        // A handle per stop under each bar.
        CHECK(record.count(kit::widget_kind::GRADIENT_STOP) == stops);

        // The first role's swatch opens the kit's picker; a hex typed there edits the working copy.
        REQUIRE(first != nullptr);
        const theme_colour_role &role = theme_colour_roles().front();
        ImGui::ActivateItemByID(first->id);
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        REQUIRE(record.count(kit::widget_kind::COLOUR_PICKER) == 1);
        const kit::record_item *hex = record.find("##hex");
        REQUIRE(hex != nullptr);
        ImGui::ActivateItemByID(hex->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        kit_test::type_text("#102030");
        draw_frame(editor, layer, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw_frame(editor, layer, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw_frame(editor, layer, scope);
        REQUIRE(panel.working().has_value());
        CHECK((panel.working()->colours.*(role.member)).r == 0x10);
        CHECK((panel.working()->colours.*(role.member)).g == 0x20);
        CHECK((panel.working()->colours.*(role.member)).b == 0x30);
        CHECK(panel.unsaved());
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("theme_editor_panel - closing the panel ends the preview, opening it again resumes it") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel &panel = open_theme_editor(layer);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Synthwave"));
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), as_imvec4(builtin("Synthwave").colours.panel)));
        panel.set_open(false);
        draw_frame(editor, layer, scope);
        CHECK_FALSE(layer.themes().previewing());
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), as_imvec4(builtin("Midnight").colours.panel)));
        // The copy survived the closed panel.
        REQUIRE(panel.working().has_value());
        CHECK(panel.unsaved());
        REQUIRE(layer.workspace()->open_panel(theme_editor_panel::REGISTRY_NAME));
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        CHECK(same(window_colour(), as_imvec4(builtin("Synthwave").colours.panel)));
        // Detaching the layer ends any preview.
        layer.on_detach(editor.context().engine_context());
        CHECK_FALSE(layer.themes().previewing());
    }

    TEST_CASE("theme_editor_panel - export writes a theme file atomically, import saves it as a user theme") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme_editor_panel panel = {};
        const std::string folder = support::utf8_from_path(directory.path());

        // A folder takes the theme's file name.
        const core::result<std::filesystem::path> exported = panel.export_file(editor.context(), "Deep Ocean", folder);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value() == directory.path() / "deep-ocean.conjure-theme.json");
        const theme_parse_result read = parse_theme(editor_test::read_text_file(exported.value()));
        REQUIRE(read.ok());
        CHECK(read.value == builtin("Deep Ocean"));
        // A file path, quoted as a file manager copies it.
        const std::string named = "\"" + support::utf8_from_path(directory.path() / "shared.json") + "\"";
        CONJURE_REQUIRE_OK(panel.export_file(editor.context(), "Autumn", named));
        CHECK(std::filesystem::is_regular_file(directory.path() / "shared.json"));

        // Importing a built-in's file is refused: built-ins are read-only.
        editor.log().clear();
        CHECK_FALSE(panel.import_file(editor.context(), support::utf8_from_path(exported.value())).has_value());
        CHECK(panel.last_problem().find("read-only") != std::string::npos);

        // A theme under its own name is saved as a user theme.
        theme mine = builtin("Deep Ocean");
        mine.name = "Shared Ocean";
        const std::filesystem::path sharedFile = directory.path() / "shared-ocean.conjure-theme.json";
        {
            const std::string text = serialise_theme(mine);
            core::vfs::native_file_system files(directory.path());
            CONJURE_REQUIRE_OK(files.write_text_file("shared-ocean.conjure-theme.json", text));
        }
        const std::string sharedPath = support::utf8_from_path(sharedFile);
        const core::result<std::string> imported = panel.import_file(editor.context(), sharedPath);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value() == "Shared Ocean");
        const theme_entry *entry = editor.context().themes().find("Shared Ocean");
        REQUIRE(entry != nullptr);
        CHECK(entry->value.colours == mine.colours);
        CHECK(panel.selected() == "Shared Ocean");
        // Imported again: it replaces the user theme of that name and says so.
        CONJURE_REQUIRE_OK(panel.import_file(editor.context(), support::utf8_from_path(sharedFile)));
        CHECK(panel.message().find("replacing") != std::string::npos);
    }

    TEST_CASE("theme_editor_panel - import and export refuse paths and files they cannot use") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme_editor_panel panel = {};
        CONJURE_CHECK_ERROR(
          panel.export_file(editor.context(), "Midnight", "relative/folder"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(panel.export_file(editor.context(), "Midnight", ""), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          panel.export_file(editor.context(), "Midnight", support::utf8_from_path(directory.path() / "no" / "x.json")),
          core::error_code::NOT_FOUND
        );
        CONJURE_CHECK_ERROR(
          panel.export_file(editor.context(), "No such theme", support::utf8_from_path(directory.path())),
          core::error_code::NOT_FOUND
        );
        CONJURE_CHECK_ERROR(
          panel.export_file(editor.context(), "Midnight", support::utf8_from_path(directory.path() / "bad?.json")),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(panel.import_file(editor.context(), "relative.json"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          panel.import_file(editor.context(), support::utf8_from_path(directory.path() / "missing.json")),
          core::error_code::NOT_FOUND
        );
        {
            core::vfs::native_file_system files(directory.path());
            const std::string_view text = R"({"name": "Broken", "colours": {"text": 3}})";
            CONJURE_REQUIRE_OK(files.write_text_file("broken.json", text));
        }
        CONJURE_CHECK_ERROR(
          panel.import_file(editor.context(), support::utf8_from_path(directory.path() / "broken.json")),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(panel.last_problem().find("colours.text") != std::string::npos);
        CHECK(editor.context().themes().find("Broken") == nullptr);
    }

    TEST_CASE("theme_editor_panel - draws the list, the actions and every editor of a working copy") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel &panel = open_theme_editor(layer);
        constexpr const char *WINDOW = "###theme_editor";
        // The layer draws the panel in the dock node of its own it floats in (3.16.8); the node is made as wide as the
        // panel tests' windows and as tall as the display, so the panel shows all of it, and the vertices of the last
        // frame are counted.
        const auto draw = [&]() {
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
            const ImGuiWindow *window = ImGui::FindWindowByName(WINDOW);
            REQUIRE(window != nullptr);
            REQUIRE(window->DockNode != nullptr);
            ImGui::DockBuilderSetNodePos(window->DockNode->ID, ImVec2(0.0f, 0.0f));
            const ImVec2 size(editor_ui_test::PANEL_SIZE.x, editor_ui_test::display_size().y);
            ImGui::DockBuilderSetNodeSize(window->DockNode->ID, size);
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
        };
        draw();
        // The colour pickers show every role, the error role's swatch included.
        const ImU32 midnightError = editor_ui_test::packed(support::theme_roles(editor.context()).error);
        const usize swatches = vertices_of_window(WINDOW, midnightError);
        CHECK(swatches > 0);
        // A user theme file that cannot be applied is listed in the error colour, with its problems.
        {
            core::vfs::native_file_system files(editor.user_config_directory() / "themes");
            const std::string_view text = R"({"name": "Broken", "base": 7})";
            CONJURE_REQUIRE_OK(files.write_text_file("broken.conjure-theme.json", text));
        }
        REQUIRE(editor.context().rescan_themes());
        const theme_entry *broken = editor.context().themes().find("Broken");
        REQUIRE(broken != nullptr);
        CHECK_FALSE(broken->valid());
        draw();
        CHECK(ImGui::FindWindowByName("###theme_editor") != nullptr);
        CHECK(panel.selected() == "Midnight");
        // editor UX round 2, OWNER ADDENDUM (more built-in themes): with 15 built-ins the Broken file's row, the last,
        // lies past the list's LIST_ROWS, so the wheel scrolls the list to its end to show it (was: every row shown).
        const kit::record_item *list = layer.kit().record().find(theme_editor_panel::LIST_KEY);
        REQUIRE(list != nullptr);
        scope.set_mouse(list->bounds.centre(), false);
        ImGui::GetIO().AddMouseWheelEvent(0.0f, -100.0f);
        draw();
        CHECK(vertices_of_window(WINDOW, midnightError) > swatches);
        // Every editor section, with a gradient fill of each kind in the chrome.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Deep Ocean"));
        draw();
        CHECK(panel.working().has_value());
        // A problem turns the label of its field to the error colour (and lists it under the editors); the preview,
        // and with it the error colour, stays the last valid copy's.
        const ImU32 oceanError = editor_ui_test::packed(support::theme_roles(editor.context()).error);
        const usize clean = vertices_of_window(WINDOW, oceanError);
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        draw();
        CHECK(editor_ui_test::packed(support::theme_roles(editor.context()).error) == oceanError);
        CHECK(vertices_of_window(WINDOW, oceanError) > clean);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("theme_editor_panel - Save writes a renamed copy as a new theme and never replaces another user theme") {
        editor_test::headless_editor editor = {};
        theme_editor_panel panel = {};
        const auto save_as = [&](std::string_view source, std::string_view name) {
            CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), source));
            theme renamed = *panel.working();
            renamed.name = std::string(name);
            CONJURE_REQUIRE_OK(panel.edit(editor.context(), renamed));
            CONJURE_REQUIRE_OK(panel.save(editor.context()));
            panel.discard(editor.context());
        };
        save_as("Deep Ocean", "Ocean");
        save_as("Midnight", "Ocean Night");
        const std::filesystem::path themes = editor.user_config_directory() / "themes";
        const theme_entry *ocean = editor.context().themes().find("Ocean");
        REQUIRE(ocean != nullptr);
        const std::filesystem::path oceanFile = themes / ocean->fileName;
        const std::string oceanText = editor_test::read_text_file(oceanFile);

        // Ocean Night renamed to another user theme's name, in other letter case: refused, that file untouched.
        CONJURE_REQUIRE_OK(panel.start_editing(editor.context(), "Ocean Night"));
        theme renamed = *panel.working();
        renamed.name = "ocean";
        renamed.metrics.rounding = 7.0f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), renamed));
        CONJURE_CHECK_ERROR(panel.save(editor.context()), core::error_code::ALREADY_EXISTS);
        CHECK(panel.last_problem().find("Ocean") != std::string::npos);
        CHECK(editor_test::read_text_file(oceanFile) == oceanText);
        CHECK(panel.unsaved());

        // A free name: a new theme beside the one it came from, which keeps its file and values.
        renamed.name = "Ocean Dusk";
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), renamed));
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        const theme_entry *dusk = editor.context().themes().find("Ocean Dusk");
        REQUIRE(dusk != nullptr);
        CHECK(dusk->value.metrics.rounding == 7.0f);
        const theme_entry *night = editor.context().themes().find("Ocean Night");
        REQUIRE(night != nullptr);
        CHECK(night->value.metrics.rounding != 7.0f);
        // Saved, the copy edits Ocean Dusk: Save replaces that file now.
        renamed.metrics.rounding = 8.0f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), renamed));
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        CHECK(editor.context().themes().find("Ocean Dusk")->value.metrics.rounding == 8.0f);

        // A duplicate named like a user theme is refused as well.
        panel.discard(editor.context());
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Autumn"));
        theme clash = *panel.working();
        clash.name = "OCEAN DUSK";
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), clash));
        CONJURE_CHECK_ERROR(panel.save(editor.context()), core::error_code::ALREADY_EXISTS);
        CHECK(editor.context().themes().find("Ocean Dusk")->value.metrics.rounding == 8.0f);
    }

    TEST_CASE("theme_editor_panel - the fill editor's kinds and stops keep their limits and survive a save") {
        theme_fill fill = {};
        fill.kind = theme_fill_kind::FLAT;
        fill.colour = theme_colour{10, 20, 30, 255};
        // Flat to linear: two equal stops at the ends.
        theme_editor_panel::change_fill_kind(fill, theme_fill_kind::LINEAR);
        REQUIRE(fill.stops.size() == 2);
        CHECK(fill.stops[0].colour == theme_colour{10, 20, 30, 255});
        CHECK(fill.stops[1].colour == theme_colour{10, 20, 30, 255});
        CHECK(fill.stops[0].position == 0.0f);
        CHECK(fill.stops[1].position == 1.0f);
        // Add stop: between the last two, in their mixed colour, up to four linear stops.
        fill.stops[1].colour = theme_colour{110, 120, 130, 255};
        CHECK(theme_editor_panel::add_fill_stop(fill));
        REQUIRE(fill.stops.size() == 3);
        CHECK(fill.stops[1].position == doctest::Approx(0.5f));
        CHECK(fill.stops[1].colour == mix_theme_colours(theme_colour{10, 20, 30, 255}, {110, 120, 130, 255}, 0.5f));
        CHECK(theme_editor_panel::add_fill_stop(fill));
        CHECK(fill.stops.size() == MAX_LINEAR_STOPS);
        CHECK_FALSE(theme_editor_panel::add_fill_stop(fill));
        CHECK(fill.stops.size() == MAX_LINEAR_STOPS);
        // Linear with four stops to radial: the middle ones go down to three.
        fill.angle = 45.0f;
        theme_editor_panel::change_fill_kind(fill, theme_fill_kind::RADIAL);
        CHECK(fill.stops.size() == MAX_RADIAL_STOPS);
        CHECK(fill.stops.front().colour == theme_colour{10, 20, 30, 255});
        CHECK(fill.stops.back().colour == theme_colour{110, 120, 130, 255});
        CHECK(fill.angle == theme_fill().angle);
        CHECK_FALSE(theme_editor_panel::add_fill_stop(fill));
        // Remove: never below two, never past the end.
        CHECK_FALSE(theme_editor_panel::remove_fill_stop(fill, 7));
        CHECK(theme_editor_panel::remove_fill_stop(fill, 1));
        CHECK(fill.stops.size() == MIN_GRADIENT_STOPS);
        CHECK_FALSE(theme_editor_panel::remove_fill_stop(fill, 0));
        // A fill whose kind changed survives the file Save writes.
        theme value = builtin("Midnight");
        value.chrome.toolbar = fill;
        const theme_parse_result read = parse_theme(serialise_theme(value));
        REQUIRE(read.ok());
        CHECK(read.value.chrome.toolbar == fill);
        // A gradient made flat keeps its first colour.
        theme_editor_panel::change_fill_kind(fill, theme_fill_kind::FLAT);
        CHECK(fill.stops.empty());
        CHECK(fill.colour == theme_colour{10, 20, 30, 255});
        CHECK(fill.centre == theme_fill().centre);
        CHECK_FALSE(theme_editor_panel::add_fill_stop(fill));
        value.chrome.toolbar = fill;
        CHECK(parse_theme(serialise_theme(value)).value.chrome.toolbar == fill);
    }

    TEST_CASE("theme_editor_panel - Set active says when the preview of the working copy still covers the theme") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel &panel = open_theme_editor(layer);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        REQUIRE(layer.themes().previewing());
        CONJURE_REQUIRE_OK(panel.set_active(editor.context(), "Autumn"));
        CHECK(editor.context().themes().active().name == "Autumn");
        CHECK(panel.message().find("working copy") != std::string::npos);
        CHECK(layer.themes().shown(editor.context()).name == "Aurora copy");
        panel.discard(editor.context());
        CHECK(layer.themes().shown(editor.context()).name == "Autumn");
        CONJURE_REQUIRE_OK(panel.set_active(editor.context(), "Midnight"));
        CHECK(panel.message() == "The editor shows Midnight now.");
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("theme_editor_panel - opens on the start screen too: themes belong to no project") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        draw_frame(editor, layer, scope);
        CHECK(ImGui::FindWindowByName("###theme_editor") == nullptr);
        (void) open_theme_editor(layer);
        draw_frame(editor, layer, scope);
        CHECK(ImGui::FindWindowByName("###theme_editor") != nullptr);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("theme_editor_panel - its tab's unsaved dot shows while the working copy has unsaved changes") {
        editor_test::headless_editor editor = {};
        theme_editor_panel panel = {};
        const auto unsaved = [&]() {
            kit::panel_chrome chrome("Themes", theme_editor_panel::REGISTRY_NAME);
            kit::panel_shell shell(chrome);
            panel.decorate(editor.context(), shell);
            CHECK(chrome.decoration().unsaved == panel.unsaved());
            return chrome.decoration().unsaved;
        };
        CHECK_FALSE(unsaved());
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        REQUIRE(panel.working().has_value());
        CHECK(unsaved());
        panel.discard(editor.context());
        CHECK_FALSE(unsaved());
    }

    TEST_CASE("theme_editor_panel - an unsaved working copy is kept: Edit and Duplicate wait for Save or Discard") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        // A user theme to Edit.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        panel.discard(editor.context());

        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        // Right after the Duplicate the source stays selected: nothing is asked of the user yet.
        CHECK(shown(editor, panel, scope).find("Save or Discard the changes") == std::string::npos);
        theme edited = *panel.working();
        edited.metrics.rounding = 5.0f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), edited));
        panel.select(editor.context(), "Autumn");
        REQUIRE(panel.working().has_value());
        CHECK(shown(editor, panel, scope).find("Save or Discard the changes") != std::string::npos);

        // Another theme, the copy's own source, a user theme: each refused, the copy untouched.
        CONJURE_CHECK_ERROR(panel.duplicate(editor.context(), "Autumn"), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(panel.duplicate(editor.context(), "Midnight"), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(panel.start_editing(editor.context(), "Aurora copy"), core::error_code::INVALID_STATE);
        CHECK(panel.last_problem().find("Midnight copy") != std::string::npos);
        // The Duplicate button is disabled, and pressed anyway (by id) it does nothing.
        frames(editor, panel, scope, 2);
        const kit::record_item *duplicate = item(theme_editor_panel::DUPLICATE_KEY);
        REQUIRE(duplicate != nullptr);
        CHECK(duplicate->has(kit::item_state_flags::DISABLED));
        press(editor, panel, scope, duplicate->id);
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Midnight copy");
        CHECK(panel.working()->metrics.rounding == 5.0f);
        CHECK(panel.unsaved());

        panel.discard(editor.context());
        CONJURE_CHECK_OK(panel.duplicate(editor.context(), "Autumn"));
        CHECK(panel.working()->name == "Autumn copy");
    }

    TEST_CASE("theme_editor_panel - selects one of two files of one name and offers no action on the shadowed one") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path themes = editor.user_config_directory() / "themes";
        {
            core::vfs::native_file_system files(themes);
            theme ocean = builtin("Deep Ocean");
            ocean.name = "Ocean";
            CONJURE_REQUIRE_OK(files.write_text_file("a.conjure-theme.json", serialise_theme(ocean)));
            ocean.metrics.rounding = 9.0f;
            CONJURE_REQUIRE_OK(files.write_text_file("b.conjure-theme.json", serialise_theme(ocean)));
            theme midnight = builtin("Midnight");
            CONJURE_REQUIRE_OK(files.write_text_file("c.conjure-theme.json", serialise_theme(midnight)));
        }
        (void) editor.context().rescan_themes();
        const theme_entry *first = editor.context().themes().find("Ocean");
        REQUIRE(first != nullptr);
        REQUIRE(first->fileName == "a.conjure-theme.json");

        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        panel.select(editor.context(), "Ocean", "b.conjure-theme.json");
        CHECK(panel.selected_file() == "b.conjure-theme.json");
        REQUIRE(panel.selected_entry(editor.context()) != nullptr);
        CHECK(panel.selected_entry(editor.context())->fileName == "b.conjure-theme.json");
        CHECK(panel.selection_is_shadowed(editor.context()));
        const std::string text = shown(editor, panel, scope);
        CHECK(text.find("b.conjure-theme.json from the themes folder") != std::string::npos);
        // Every action on it is disabled, and a disabled kit button never acts, pressed by id included: no dialog
        // opens and nothing is deleted.
        for (const std::string_view key : {
               theme_editor_panel::SET_ACTIVE_KEY,
               theme_editor_panel::EDIT_KEY,
               theme_editor_panel::DUPLICATE_KEY,
               theme_editor_panel::DELETE_KEY,
             }) {
            CAPTURE(key);
            const kit::record_item *action = item(key);
            REQUIRE(action != nullptr);
            CHECK(action->has(kit::item_state_flags::DISABLED));
        }
        press(editor, panel, scope, theme_editor_panel::DELETE_KEY);
        CHECK(item(theme_editor_panel::DELETE_DIALOG_KEY) == nullptr);
        CHECK(std::filesystem::is_regular_file(themes / "a.conjure-theme.json"));
        CHECK(std::filesystem::is_regular_file(themes / "b.conjure-theme.json"));
        // Its values show read-only: the fields are disabled.
        const kit::record_item *name = item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD);
        REQUIRE(name != nullptr);
        CHECK(name->has(kit::item_state_flags::DISABLED));

        // By name, the first: not shadowed.
        panel.select(editor.context(), "Ocean");
        CHECK(panel.selected_file() == "a.conjure-theme.json");
        CHECK_FALSE(panel.selection_is_shadowed(editor.context()));
        // A user file with a built-in's name is shadowed by the built-in.
        panel.select(editor.context(), "Midnight", "c.conjure-theme.json");
        CHECK(panel.selection_is_shadowed(editor.context()));
        panel.select(editor.context(), "Midnight");
        CHECK(panel.selected_file().empty());
        CHECK_FALSE(panel.selection_is_shadowed(editor.context()));
    }

    TEST_CASE("regression - theme_editor_panel a shadowed entry's Export and fields never reach the other file") {
        // Export and the fields found the theme by name: with b selected, Export wrote a's theme, the fields showed
        // a's values, and a change made a working copy of a, whose Save replaced a's file.
        editor_test::headless_editor editor = {};
        testing::temp_directory exports = {};
        const std::filesystem::path themes = editor.user_config_directory() / "themes";
        {
            core::vfs::native_file_system files(themes);
            theme ocean = builtin("Deep Ocean");
            ocean.name = "Ocean";
            ocean.fonts.ui = "Alpha Sans";
            CONJURE_REQUIRE_OK(files.write_text_file("a.conjure-theme.json", serialise_theme(ocean)));
            ocean.fonts.ui = "Beta Sans";
            CONJURE_REQUIRE_OK(files.write_text_file("b.conjure-theme.json", serialise_theme(ocean)));
        }
        (void) editor.context().rescan_themes();
        const std::string firstText = editor_test::read_text_file(themes / "a.conjure-theme.json");
        const std::string secondText = editor_test::read_text_file(themes / "b.conjure-theme.json");

        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        panel.select(editor.context(), "Ocean", "b.conjure-theme.json");
        REQUIRE(panel.selection_is_shadowed(editor.context()));
        frames(editor, panel, scope, 2);
        // The colour and chrome editors closed, so the font fields lie inside the window and are drawn.
        toggle_section(editor, panel, scope, "colours");
        toggle_section(editor, panel, scope, "chrome");

        // The fields show b's own values.
        const std::string text = shown(editor, panel, scope);
        CHECK(text.find("Beta Sans") != std::string::npos);
        CHECK(text.find("Alpha Sans") == std::string::npos);

        // A change makes no working copy of a.
        theme changed = editor.context().themes().find("Ocean")->value;
        changed.metrics.rounding = 2.0f;
        CONJURE_CHECK_ERROR(panel.edit(editor.context(), changed), core::error_code::INVALID_STATE);
        CHECK_FALSE(panel.working().has_value());
        CHECK(panel.last_problem().find("remove b.conjure-theme.json from the themes folder") != std::string::npos);

        // A folder typed for Export, whose button is disabled: pressed anyway, it writes nothing.
        const kit::record_item *path = item(std::string("##") + std::string(theme_editor_panel::EXPORT_PATH_KEY));
        REQUIRE(path != nullptr);
        type_into(editor, panel, scope, path->id, support::utf8_from_path(exports.path()).c_str());
        const kit::record_item *exportButton = item(theme_editor_panel::EXPORT_KEY);
        REQUIRE(exportButton != nullptr);
        CHECK(exportButton->has(kit::item_state_flags::DISABLED));
        press(editor, panel, scope, exportButton->id);
        CHECK(std::filesystem::is_empty(exports.path()));
        CHECK(editor_test::read_text_file(themes / "a.conjure-theme.json") == firstText);
        CHECK(editor_test::read_text_file(themes / "b.conjure-theme.json") == secondText);

        // The entry its name finds shows its own values, and its Export writes it to the typed folder.
        panel.select(editor.context(), "Ocean");
        CHECK_FALSE(panel.selection_is_shadowed(editor.context()));
        CHECK(shown(editor, panel, scope).find("Alpha Sans") != std::string::npos);
        press(editor, panel, scope, theme_editor_panel::EXPORT_KEY);
        const std::filesystem::path exported = exports.path() / "ocean.conjure-theme.json";
        REQUIRE(std::filesystem::is_regular_file(exported));
        CHECK(editor_test::read_text_file(exported) == firstText);
    }

    TEST_CASE("theme_editor_panel - Delete asks first in a dialog naming the file, and Escape cancels") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Autumn"));
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        panel.discard(editor.context());
        panel.select(editor.context(), "Autumn copy");
        const std::string fileName = editor.context().themes().find("Autumn copy")->fileName;
        frames(editor, panel, scope, 2);

        press(editor, panel, scope, theme_editor_panel::DELETE_KEY);
        const kit::record_item *dialog = item(theme_editor_panel::DELETE_DIALOG_KEY);
        REQUIRE(dialog != nullptr);
        CHECK(dialog->kind == kit::widget_kind::DIALOG);
        CHECK(record().text_of(*dialog) == "Delete Theme");
        CHECK(editor.context().themes().find("Autumn copy") != nullptr);
        const std::string question = shown(editor, panel, scope);
        CHECK(question.find("Delete Autumn copy?") != std::string::npos);
        CHECK(question.find("This can't be undone.") != std::string::npos);
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(item("confirm"))) == "Delete");
        CHECK(record().text_of(CONJURE_REQUIRE_NOT_NULL(item("cancel"))) == "Cancel");

        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        frames(editor, panel, scope, 2);
        CHECK(item(theme_editor_panel::DELETE_DIALOG_KEY) == nullptr);
        CHECK(editor.context().themes().find("Autumn copy") != nullptr);
        // Enter alone deletes nothing either: the dialog is destructive, only its button confirms.
        press(editor, panel, scope, theme_editor_panel::DELETE_KEY);
        REQUIRE(item(theme_editor_panel::DELETE_DIALOG_KEY) != nullptr);
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        frames(editor, panel, scope, 2);
        CHECK(editor.context().themes().find("Autumn copy") != nullptr);

        // Confirmed with its button: the file goes.
        REQUIRE(item(theme_editor_panel::DELETE_DIALOG_KEY) != nullptr);
        press(editor, panel, scope, "confirm");
        CHECK(item(theme_editor_panel::DELETE_DIALOG_KEY) == nullptr);
        CHECK(editor.context().themes().find("Autumn copy") == nullptr);
        CHECK_FALSE(std::filesystem::exists(editor.user_config_directory() / "themes" / fileName));
        CHECK(panel.message() == "Deleted Autumn copy.");
    }

    TEST_CASE("theme_editor_panel - a delete confirmed after the name came to find another file deletes nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path themes = editor.user_config_directory() / "themes";
        {
            core::vfs::native_file_system files(themes);
            theme ocean = builtin("Deep Ocean");
            ocean.name = "Ocean";
            CONJURE_REQUIRE_OK(files.write_text_file("b.conjure-theme.json", serialise_theme(ocean)));
        }
        (void) editor.context().rescan_themes();
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        panel.select(editor.context(), "Ocean");
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, theme_editor_panel::DELETE_KEY);
        REQUIRE(item(theme_editor_panel::DELETE_DIALOG_KEY) != nullptr);
        // While the dialog asks about b's file, a file that sorts first comes to name the theme too: the command
        // would find that one now.
        {
            core::vfs::native_file_system files(themes);
            theme ocean = builtin("Deep Ocean");
            ocean.name = "Ocean";
            CONJURE_REQUIRE_OK(files.write_text_file("a.conjure-theme.json", serialise_theme(ocean)));
        }
        (void) editor.context().rescan_themes();
        REQUIRE(editor.context().themes().find("Ocean")->fileName == "a.conjure-theme.json");
        press(editor, panel, scope, "confirm");
        CHECK(panel.last_problem() == "b.conjure-theme.json is no longer the theme named Ocean: nothing was deleted.");
        CHECK(std::filesystem::is_regular_file(themes / "a.conjure-theme.json"));
        CHECK(std::filesystem::is_regular_file(themes / "b.conjure-theme.json"));
        CHECK(item(theme_editor_panel::DELETE_DIALOG_KEY) == nullptr);
    }

    TEST_CASE("theme_editor_panel - a text field commits when its edit ends, not while it is typed into") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Autumn"));
        frames(editor, panel, scope, 2);
        const kit::record_item *name = item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD);
        REQUIRE(name != nullptr);
        // Activated from the keyboard, the field selects its text: what is typed replaces it.
        ImGui::ActivateItemByID(name->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        kit_test::type_text("Harvest");
        frames(editor, panel, scope, 2);
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Autumn copy");
        // Enter ends the edit: the name commits once.
        kit_test::key(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Enter, false);
        frames(editor, panel, scope, 2);
        CHECK(panel.working()->name == "Harvest");
        // Escape puts the text back: nothing changes.
        ImGui::ActivateItemByID(item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD)->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        kit_test::type_text("Winter");
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        frames(editor, panel, scope, 2);
        CHECK(panel.working()->name == "Harvest");
    }

    TEST_CASE("theme_editor_panel - the tool row: Edit only for a user theme, Save and Discard only for a copy") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        // A built-in, the active one: Set active and Delete disabled, no Edit (editing it is Duplicate), no copy.
        panel.select(editor.context(), "Midnight");
        frames(editor, panel, scope, 2);
        REQUIRE(item(theme_editor_panel::SET_ACTIVE_KEY) != nullptr);
        CHECK(item(theme_editor_panel::SET_ACTIVE_KEY)->has(kit::item_state_flags::DISABLED));
        CHECK(item(theme_editor_panel::EDIT_KEY) == nullptr);
        REQUIRE(item(theme_editor_panel::DUPLICATE_KEY) != nullptr);
        CHECK_FALSE(item(theme_editor_panel::DUPLICATE_KEY)->has(kit::item_state_flags::DISABLED));
        REQUIRE(item(theme_editor_panel::DELETE_KEY) != nullptr);
        CHECK(item(theme_editor_panel::DELETE_KEY)->has(kit::item_state_flags::DISABLED));
        CHECK(item(theme_editor_panel::SAVE_KEY) == nullptr);
        CHECK(item(theme_editor_panel::DISCARD_KEY) == nullptr);

        // Another built-in: Set active sends editor.theme.set (no windowed UI here: refused, and said why).
        panel.select(editor.context(), "Autumn");
        frames(editor, panel, scope, 2);
        CHECK_FALSE(item(theme_editor_panel::SET_ACTIVE_KEY)->has(kit::item_state_flags::DISABLED));
        press(editor, panel, scope, theme_editor_panel::SET_ACTIVE_KEY);
        CHECK(panel.last_problem().find("no workspace") != std::string::npos);

        // Duplicate makes a copy: Save (the accent fill while it holds unsaved changes) and Discard join the row.
        press(editor, panel, scope, theme_editor_panel::DUPLICATE_KEY);
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Autumn copy");
        const kit::record_item *save = item(theme_editor_panel::SAVE_KEY);
        REQUIRE(save != nullptr);
        CHECK(save->fill == kit::colour_token::ACCENT_FILL);
        CHECK_FALSE(save->has(kit::item_state_flags::DISABLED));
        REQUIRE(item(theme_editor_panel::DISCARD_KEY) != nullptr);
        // A copy that breaks a rule cannot be saved: Save is disabled.
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        frames(editor, panel, scope, 2);
        CHECK(item(theme_editor_panel::SAVE_KEY)->has(kit::item_state_flags::DISABLED));
        // Fixed and saved: Save stays, framed now, and the saved user theme has Edit and an enabled Delete.
        unreadable.colours.text = builtin("Autumn").colours.text;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, theme_editor_panel::SAVE_KEY);
        CHECK_FALSE(panel.unsaved());
        CHECK(editor.context().themes().find("Autumn copy") != nullptr);
        CHECK(item(theme_editor_panel::SAVE_KEY)->fill == kit::colour_token::CONTROL);
        REQUIRE(item(theme_editor_panel::EDIT_KEY) != nullptr);
        CHECK_FALSE(item(theme_editor_panel::DELETE_KEY)->has(kit::item_state_flags::DISABLED));
        // Discard drops the copy.
        press(editor, panel, scope, theme_editor_panel::DISCARD_KEY);
        CHECK_FALSE(panel.working().has_value());
        CHECK(item(theme_editor_panel::SAVE_KEY) == nullptr);
        // Edit makes a copy of the user theme under its own name.
        press(editor, panel, scope, theme_editor_panel::EDIT_KEY);
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Autumn copy");
        CHECK_FALSE(panel.unsaved());
    }

    TEST_CASE("theme_editor_panel - the File row names the file of what the fields show: the copy's or the entry's") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        const auto file = [&]() {
            frames(editor, panel, scope, 2);
            const kit::record_item *label = item_after("file", kit::widget_kind::LABEL);
            REQUIRE(label != nullptr);
            return std::string(record().text_of(*label));
        };
        // A built-in selected, no copy.
        CHECK(file() == "Built-in, read-only");
        // A copy of it is a new theme: no file until Save, though the built-in stays selected.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        CHECK(file() == "Not saved yet");
        // Saved, the copy edits its user theme, whose file Save replaces.
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        const std::string saved = editor.context().themes().find("Midnight copy")->fileName;
        CHECK(file() == saved);
        // Without a copy, a user theme shows its own file.
        panel.discard(editor.context());
        panel.select(editor.context(), "Midnight copy");
        CHECK(file() == saved);
    }

    TEST_CASE("theme_editor_panel - the list: one row per theme, marked, the selected one selected, a click selects") {
        editor_test::headless_editor editor = {};
        {
            core::vfs::native_file_system files(editor.user_config_directory() / "themes");
            const std::string_view text = R"({"name": "Broken", "base": 7})";
            CONJURE_REQUIRE_OK(files.write_text_file("broken.conjure-theme.json", text));
        }
        REQUIRE(editor.context().rescan_themes());
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        frames(editor, panel, scope, 2);
        const std::span<const theme_entry> entries = editor.context().themes().entries();
        const auto tree_rows = [&]() {
            std::vector<kit::record_item> rows = {};
            for (const kit::record_item &each : record().items()) {
                if (each.kind == kit::widget_kind::TREE_ROW) {
                    rows.push_back(each);
                }
            }
            return rows;
        };
        // The row whose text starts with the name 'name' (a whole word of it); nullopt when none is drawn.
        const auto row_named = [&](std::string_view name) -> std::optional<kit::record_item> {
            for (const kit::record_item &each : tree_rows()) {
                const std::string_view text = record().text_of(each);
                if (text.starts_with(name) && (text.size() == name.size() || text[name.size()] == ' ')) {
                    return each;
                }
            }
            return std::nullopt;
        };
        // editor UX round 2, OWNER ADDENDUM (more built-in themes): 15 built-ins and the broken file are more rows than
        // the list's LIST_ROWS, so the list scrolls and draws only the rows in view (was: every row drawn at once).
        REQUIRE(entries.size() > theme_editor_panel::LIST_ROWS + 1);
        CHECK(tree_rows().size() >= theme_editor_panel::LIST_ROWS);
        CHECK(tree_rows().size() < entries.size());
        // Each entry in turn, selected (the list scrolls it into view): its row, the one selected, reads its name and
        // marks. The active built-in reads so; the broken file cannot be applied, in the error tone.
        for (usize index = 0; index < entries.size(); ++index) {
            CAPTURE(index);
            panel.select(editor.context(), entries[index].name, entries[index].fileName);
            frames(editor, panel, scope, 2);
            std::vector<kit::record_item> selected = {};
            for (const kit::record_item &each : tree_rows()) {
                if (each.fill == kit::colour_token::ACCENT_SOFT) {
                    selected.push_back(each);
                }
            }
            REQUIRE(selected.size() == 1);
            const std::string_view text = record().text_of(selected.front());
            CHECK(text.starts_with(entries[index].name));
            if (entries[index].name == "Midnight") {
                CHECK(text.find("built-in, active") != std::string_view::npos);
            } else if (entries[index].builtIn) {
                CHECK(text.find("built-in") != std::string_view::npos);
            }
            if (!entries[index].valid()) {
                CHECK(text.find("cannot be applied") != std::string_view::npos);
            }
        }
        // A press on a row selects its entry: back at the list's top, Autumn's row.
        panel.select(editor.context(), "Midnight");
        frames(editor, panel, scope, 2);
        const std::optional<kit::record_item> autumn = row_named("Autumn");
        REQUIRE(autumn.has_value());
        CHECK(autumn->fill != kit::colour_token::ACCENT_SOFT);
        press(editor, panel, scope, autumn->id);
        CHECK(panel.selected() == "Autumn");
        frames(editor, panel, scope, 2);
        const std::optional<kit::record_item> after = row_named("Autumn");
        REQUIRE(after.has_value());
        CHECK(after->fill == kit::colour_token::ACCENT_SOFT);
    }

    TEST_CASE("theme_editor_panel - every token row edits the working copy: fills, fonts and metrics") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        // Aurora: a linear title, a flat toolbar, a linear status and a radial backdrop.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        frames(editor, panel, scope, 2);
        // A row per colour role, keyed by the role, its swatch alpha only where no rule reads the role.
        for (const theme_colour_role &role : theme_colour_roles()) {
            CAPTURE(role.name);
            CHECK(item_after(role.name, kit::widget_kind::COLOUR_SWATCH) != nullptr);
        }
        // The chrome fills, below the colours: a group each, the kind its detail; the radial one has its centre, the
        // linear one its angle.
        toggle_section(editor, panel, scope, "colours");
        const kit::record_item *title = item("title");
        REQUIRE(title != nullptr);
        CHECK(title->kind == kit::widget_kind::PROPERTY_GROUP);
        CHECK(record().text_of(*title).find("Linear") != std::string_view::npos);
        REQUIRE(item("viewportBackdrop") != nullptr);
        CHECK(record().text_of(*item("viewportBackdrop")).find("Radial") != std::string_view::npos);
        CHECK(item_after("centre", kit::widget_kind::VECTOR_FIELD) != nullptr);

        // The title's angle typed.
        const kit::record_item *angle = item_after("angle", kit::widget_kind::NUMBER_FIELD);
        REQUIRE(angle != nullptr);
        type_into(editor, panel, scope, angle->id, "45");
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->chrome.title.angle == 45.0f);
        // The rounding typed, held to the theme's limit.
        toggle_section(editor, panel, scope, "chrome");
        const kit::record_item *rounding = item_after("rounding", kit::widget_kind::NUMBER_FIELD);
        REQUIRE(rounding != nullptr);
        type_into(editor, panel, scope, rounding->id, "3");
        CHECK(panel.working()->metrics.rounding == 3.0f);
        type_into(editor, panel, scope, item_after("rounding", kit::widget_kind::NUMBER_FIELD)->id, "1000");
        CHECK(panel.working()->metrics.rounding == MAX_ROUNDING);
        // The font size and families typed.
        type_into(editor, panel, scope, item_after("size", kit::widget_kind::NUMBER_FIELD)->id, "15");
        CHECK(panel.working()->fonts.size == 15.0f);
        type_into(editor, panel, scope, item_after("ui", kit::widget_kind::TEXT_FIELD)->id, "Noto Sans");
        CHECK(panel.working()->fonts.ui == "Noto Sans");
        type_into(editor, panel, scope, item_after("mono", kit::widget_kind::TEXT_FIELD)->id, "JetBrains Mono");
        CHECK(panel.working()->fonts.mono == "JetBrains Mono");
        CHECK(panel.unsaved());
        CHECK(panel.problems().empty());
    }

    TEST_CASE("theme_editor_panel - a field a problem concerns takes the INVALID mark, and the problem is listed") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        frames(editor, panel, scope, 2);
        const kit::record_item *clean = item_after("text", kit::widget_kind::COLOUR_SWATCH);
        REQUIRE(clean != nullptr);
        CHECK(clean->line != kit::colour_token::ERR);
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        frames(editor, panel, scope, 2);
        const kit::record_item *marked = item_after("text", kit::widget_kind::COLOUR_SWATCH);
        REQUIRE(marked != nullptr);
        CHECK(marked->line == kit::colour_token::ERR);
        // The panel's own field stays unmarked; each problem is a line of the Theme section, in the error colour.
        CHECK(item_after("panel", kit::widget_kind::COLOUR_SWATCH)->line != kit::colour_token::ERR);
        const std::string text = shown(editor, panel, scope);
        CHECK(text.find("The preview keeps the last version without problems") != std::string::npos);
        for (const theme_problem &problem : panel.problems()) {
            CAPTURE(to_string(problem));
            CHECK(text.find(to_string(problem)) != std::string::npos);
        }
    }

    TEST_CASE("theme_editor_panel - Import reads the typed path through its button") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        theme mine = builtin("Deep Ocean");
        mine.name = "Typed Ocean";
        {
            core::vfs::native_file_system files(directory.path());
            CONJURE_REQUIRE_OK(files.write_text_file("typed.conjure-theme.json", serialise_theme(mine)));
        }
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        frames(editor, panel, scope, 2);
        const kit::record_item *path = item(std::string("##") + std::string(theme_editor_panel::IMPORT_PATH_KEY));
        REQUIRE(path != nullptr);
        const std::string file = support::utf8_from_path(directory.path() / "typed.conjure-theme.json");
        type_into(editor, panel, scope, path->id, file.c_str());
        // Typed only: nothing imported until the button is pressed.
        CHECK(editor.context().themes().find("Typed Ocean") == nullptr);
        press(editor, panel, scope, theme_editor_panel::IMPORT_KEY);
        const theme_entry *entry = editor.context().themes().find("Typed Ocean");
        REQUIRE(entry != nullptr);
        CHECK(entry->value.colours == mine.colours);
        CHECK(panel.selected() == "Typed Ocean");
        CHECK(panel.message().starts_with("Imported Typed Ocean"));
    }

    TEST_CASE("theme_editor_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        {
            core::vfs::native_file_system files(editor.user_config_directory() / "themes");
            const std::string_view text = R"({"name": "Broken", "base": 7})";
            CONJURE_REQUIRE_OK(files.write_text_file("broken.conjure-theme.json", text));
        }
        REQUIRE(editor.context().rescan_themes());
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        frames(editor, panel, scope, 2);
        kit_test::kit_probe_scope probe;
        const auto swept = [&]() {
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
        };
        // A built-in selected; a working copy that breaks a rule (its marks and problem lines); the delete dialog
        // over a user theme.
        swept();
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        swept();
        panel.discard(editor.context());
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Synthwave"));
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        panel.discard(editor.context());
        panel.select(editor.context(), "Synthwave copy");
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, theme_editor_panel::DELETE_KEY);
        REQUIRE(item(theme_editor_panel::DELETE_DIALOG_KEY) != nullptr);
        swept();
    }

    TEST_CASE("regression - phase4b tools-1 a number typed makes no working copy until it commits a new value") {
        // Each keystroke of a number's text edit counted as a change: the first one made a working copy of the
        // built-in (a duplicate, unsaved), which Escape or the same value typed again left behind.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        panel.select(editor.context(), "Midnight");
        frames(editor, panel, scope, 2);
        toggle_section(editor, panel, scope, "colours");
        toggle_section(editor, panel, scope, "chrome");
        const f32 rounding = builtin("Midnight").metrics.rounding;
        const f32 size = builtin("Midnight").fonts.size;
        const auto field = [&](std::string_view row) {
            frames(editor, panel, scope, 2);
            const kit::record_item *found = item_after(row, kit::widget_kind::NUMBER_FIELD);
            REQUIRE_MESSAGE(found != nullptr, row);
            return found->id;
        };
        for (const std::string_view row : {"rounding", "size"}) {
            CAPTURE(row);
            // Typed into, the edit still open: no copy.
            ImGui::ActivateItemByID(field(row));
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            frames(editor, panel, scope, 2);
            kit_test::type_text("7");
            frames(editor, panel, scope, 2);
            CHECK_FALSE(panel.working().has_value());
            // Escape puts the value back: still none, nothing unsaved.
            kit_test::key(ImGuiKey_Escape, true);
            draw(editor, panel, scope);
            kit_test::key(ImGuiKey_Escape, false);
            frames(editor, panel, scope, 2);
            CHECK_FALSE(panel.working().has_value());
            CHECK_FALSE(panel.unsaved());
            // The value it holds, typed and committed: none either.
            const f32 held = row == "rounding" ? rounding : size;
            type_into(editor, panel, scope, field(row), std::format("{}", held).c_str());
            CHECK_FALSE(panel.working().has_value());
        }
        // A new value commits: the copy of the built-in holds it.
        type_into(editor, panel, scope, field("rounding"), "7");
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->name == "Midnight copy");
        CHECK(panel.working()->metrics.rounding == 7.0f);
        CHECK(panel.unsaved());

        // A fill's angle on another built-in (Aurora's linear title): the same.
        panel.discard(editor.context());
        panel.select(editor.context(), "Aurora");
        toggle_section(editor, panel, scope, "chrome");
        ImGui::ActivateItemByID(field("angle"));
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        kit_test::type_text("45");
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.working().has_value());
        kit_test::key(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        kit_test::key(ImGuiKey_Escape, false);
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.working().has_value());
        type_into(editor, panel, scope, field("angle"), "45");
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->chrome.title.angle == 45.0f);
    }

    TEST_CASE("theme_editor_panel - a fill's kind dropdown and the density dropdown edit the working copy") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        // Aurora: a linear title of four stops, a flat toolbar, a radial backdrop.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        const theme aurora = builtin("Aurora");
        frames(editor, panel, scope, 2);
        toggle_section(editor, panel, scope, "colours");

        // Linear to radial: the middle stops go down to three, the angle back to its default.
        choose(editor, panel, scope, "title", "Radial");
        REQUIRE(panel.working().has_value());
        const theme_fill &title = panel.working()->chrome.title;
        CHECK(title.kind == theme_fill_kind::RADIAL);
        CHECK(title.stops.size() == MAX_RADIAL_STOPS);
        CHECK(title.stops.front() == aurora.chrome.title.stops.front());
        CHECK(title.stops.back() == aurora.chrome.title.stops.back());
        CHECK(title.angle == theme_fill().angle);
        CHECK(record().text_of(*item("title")).find("Radial") != std::string_view::npos);
        // Flat to linear: two stops of the flat colour.
        choose(editor, panel, scope, "toolbar", "Linear");
        const theme_fill &toolbar = panel.working()->chrome.toolbar;
        CHECK(toolbar.kind == theme_fill_kind::LINEAR);
        REQUIRE(toolbar.stops.size() == 2);
        CHECK(toolbar.stops[0].colour == aurora.chrome.toolbar.colour);
        CHECK(toolbar.stops[1].colour == aurora.chrome.toolbar.colour);
        // Radial to flat: its first colour, the centre back to its default.
        choose(editor, panel, scope, "viewportBackdrop", "Flat");
        const theme_fill &backdrop = panel.working()->chrome.viewportBackdrop;
        CHECK(backdrop.kind == theme_fill_kind::FLAT);
        CHECK(backdrop.stops.empty());
        CHECK(backdrop.colour == aurora.chrome.viewportBackdrop.stops.front().colour);
        CHECK(backdrop.centre == theme_fill().centre);
        // The kind it already has changes nothing.
        const theme before = *panel.working();
        choose(editor, panel, scope, "viewportBackdrop", "Flat");
        CHECK(*panel.working() == before);

        // Density.
        toggle_section(editor, panel, scope, "chrome");
        REQUIRE(panel.working()->metrics.density == theme_density::COMFORTABLE);
        choose(editor, panel, scope, "density", "Spacious");
        CHECK(panel.working()->metrics.density == theme_density::SPACIOUS);
        choose(editor, panel, scope, "density", "Compact");
        CHECK(panel.working()->metrics.density == theme_density::COMPACT);
        CHECK(panel.unsaved());
    }

    TEST_CASE("theme_editor_panel - one Show As choice covers opaque and translucent roles until reset") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        type_hex(editor, panel, scope, "overlay", "#10203080");
        const auto expected = panel.working()->colours;
        const auto choose = [&](std::string_view key) {
            const auto &chip = CONJURE_REQUIRE_NOT_NULL(item_after("text", kit::widget_kind::COLOUR_SWATCH));
            editor_ui_test::right_click_row(chip.bounds.centre(), [&] { draw(editor, panel, scope); });
            press(editor, panel, scope, "Show As");
            press(editor, panel, scope, key);
            draw(editor, panel, scope);
        };
        const auto packed = [&](std::string_view role) {
            const auto &row = CONJURE_REQUIRE_NOT_NULL(item(role));
            const auto &field = CONJURE_REQUIRE_NOT_NULL(keyed_after(role, kit::widget_kind::TEXT_FIELD, "##role"));
            REQUIRE(field.bounds.centre().y == row.bounds.centre().y);
            return record().text_of(field);
        };
        choose("hex");
        CHECK(packed("overlay") == "#10203080");
        CHECK(packed("text").size() == 7);
        const auto &choices = editor.context().user_settings().valueForms;
        REQUIRE(choices.contains("theme.colour"));
        CHECK(choices.find("theme.colour")->second == "hex");
        (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", "integer"}}));
        draw(editor, panel, scope);
        CHECK(packed("overlay") == "#10203080");
        choose("integer");
        CHECK_FALSE(choices.contains("theme.colour"));
        const auto &number = CONJURE_REQUIRE_NOT_NULL(keyed_after("overlay", kit::widget_kind::NUMBER_FIELD, "##role"));
        CHECK(record().text_of(number) == "270545024");
        CHECK(panel.working()->colours == expected);
    }

    TEST_CASE("theme_editor_panel - a colour paste edits only the working copy until saved and can be discarded") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        type_hex(editor, panel, scope, "overlay", "#10203080");
        const auto saved = panel.save(editor.context());
        CONJURE_REQUIRE_OK(saved);
        const auto original = panel.working()->colours;
        kit::set_clipboard_text("rgba255(10, 20, 30, 64)");
        const auto open = [&] {
            frames(editor, panel, scope, 2);
            const auto &row = CONJURE_REQUIRE_NOT_NULL(item("overlay"));
            const math::vec2 label(row.bounds.min.x + 40.0f, row.bounds.centre().y);
            editor_ui_test::right_click_row(label, [&] { draw(editor, panel, scope); });
        };
        open();
        press(editor, panel, scope, "Paste");
        CHECK(panel.unsaved());
        CHECK(panel.working()->colours.overlay == theme_colour{10, 20, 30, 64});
        const auto &stored = CONJURE_REQUIRE_NOT_NULL(editor.context().themes().find(saved.value()));
        CHECK(stored.value.colours == original);
        open();
        press(editor, panel, scope, "Copy As");
        press(editor, panel, scope, "hex");
        CHECK(kit::clipboard_text() == "#0a141e40");
        panel.discard(editor.context());
        CHECK_FALSE(panel.unsaved());
        CHECK_FALSE(panel.working().has_value());
        CONJURE_REQUIRE_OK(panel.start_editing(editor.context(), saved.value()));
        REQUIRE(panel.working().has_value());
        CHECK(panel.working()->colours == original);
    }

    TEST_CASE("theme_editor_panel - colour channels round to the nearest byte and survive a save and reload") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        type_hex(editor, panel, scope, "overlay", "#10203080");
        auto expected = builtin("Aurora").colours;
        expected.overlay = {0x10, 0x20, 0x30, 0x80};
        REQUIRE(panel.working()->colours == expected);

        const auto &blue = CONJURE_REQUIRE_NOT_NULL(keyed_after("overlay", kit::widget_kind::NUMBER_FIELD, "##z"));
        type_into(editor, panel, scope, blue.id, "0.5");
        expected.overlay.b = 128;
        CHECK(panel.working()->colours == expected);
        const auto &alpha = CONJURE_REQUIRE_NOT_NULL(keyed_after("overlay", kit::widget_kind::NUMBER_FIELD, "##w"));
        type_into(editor, panel, scope, alpha.id, "0.333");
        expected.overlay.a = 85;
        CHECK(panel.working()->colours == expected);
        frames(editor, panel, scope, 3);
        CHECK(panel.working()->colours == expected);
        const auto saved = panel.save(editor.context());
        CONJURE_REQUIRE_OK(saved);
        editor.context().themes().reload();
        const auto &entry = CONJURE_REQUIRE_NOT_NULL(editor.context().themes().find(saved.value()));
        CHECK(entry.value.colours == expected);
    }

    TEST_CASE("theme_editor_panel - an edit makes a colour that may not be translucent opaque, a status stop's too") {
        // The readability rules read the text roles and the status fill's colours: an edit there writes them opaque,
        // also where the copy held them translucent (a theme that broke the ALPHA rule).
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        theme translucent = *panel.working();
        translucent.colours.text.a = 128;
        for (theme_gradient_stop &stop : translucent.chrome.status.stops) {
            stop.colour.a = 128;
        }
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), translucent));
        REQUIRE_FALSE(panel.problems().empty());
        REQUIRE_FALSE(theme_editor_panel::role_may_be_translucent("text"));

        // The text role's hex typed: its alpha 255 (the picker without alpha writes only the colour).
        type_hex(editor, panel, scope, "text", "#d0d4dc");
        CHECK(panel.working()->colours.text == theme_colour{0xd0, 0xd4, 0xdc, 255});
        // A role that may be translucent keeps its alpha.
        REQUIRE(theme_editor_panel::role_may_be_translucent("overlay"));
        type_hex(editor, panel, scope, "overlay", "#10203080");
        CHECK(panel.working()->colours.overlay == theme_colour{0x10, 0x20, 0x30, 0x80});

        // The status fill's selected stop moved: every stop of that fill is opaque again.
        toggle_section(editor, panel, scope, "colours");
        frames(editor, panel, scope, 2);
        const kit::record_item *position = keyed_after("status", kit::widget_kind::NUMBER_FIELD, "##position");
        REQUIRE(position != nullptr);
        type_into(editor, panel, scope, position->id, "0.3");
        const std::vector<theme_gradient_stop> &stops = panel.working()->chrome.status.stops;
        REQUIRE_FALSE(stops.empty());
        CHECK(stops.front().position == doctest::Approx(0.3f));
        for (const theme_gradient_stop &stop : stops) {
            CHECK(stop.colour.a == 255);
        }
        // Another fill's stops keep what they hold (the title may be translucent).
        CHECK(panel.working()->chrome.title.stops == builtin("Aurora").chrome.title.stops);
    }

    TEST_CASE("theme_editor_panel - the status text, grid and major grid swatches edit the working copy") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        frames(editor, panel, scope, 2);
        toggle_section(editor, panel, scope, "colours");
        type_hex(editor, panel, scope, "status_text", "#fafbfc");
        CHECK(panel.working()->chrome.statusText == theme_colour{0xfa, 0xfb, 0xfc, 255});
        type_hex(editor, panel, scope, "grid", "#203040");
        CHECK(panel.working()->chrome.grid.r == 0x20);
        CHECK(panel.working()->chrome.grid.b == 0x40);
        type_hex(editor, panel, scope, "grid_major", "#405060");
        CHECK(panel.working()->chrome.gridMajor.r == 0x40);
        CHECK(panel.working()->chrome.gridMajor.b == 0x60);
        // The grid lines may be translucent: their alpha stays.
        CHECK(panel.working()->chrome.grid.a == builtin("Midnight").chrome.grid.a);
        CHECK(panel.unsaved());
    }

    TEST_CASE("theme_editor_panel - Reload asks the theme applier for the font files again") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme_editor_panel &panel = open_theme_editor(layer);
        constexpr const char *WINDOW = "###theme_editor";
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        // The panel's node as tall as the display, so the Fonts section shows once Colours and Chrome close.
        const ImGuiWindow *window = ImGui::FindWindowByName(WINDOW);
        REQUIRE(window != nullptr);
        REQUIRE(window->DockNode != nullptr);
        ImGui::DockBuilderSetNodePos(window->DockNode->ID, ImVec2(0.0f, 0.0f));
        ImGui::DockBuilderSetNodeSize(window->DockNode->ID, ImVec2(editor_ui_test::PANEL_SIZE.x, 1400.0f));
        const auto press_in_layer = [&](std::string_view key) {
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
            const kit::record_item *found = layer.kit().record().find(key);
            REQUIRE_MESSAGE(found != nullptr, key);
            ImGui::ActivateItemByID(found->id);
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
        };
        press_in_layer("colours");
        press_in_layer("chrome");
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        const u32 loads = layer.themes().font_loads();
        press_in_layer(theme_editor_panel::RELOAD_FONTS_KEY);
        CHECK(layer.themes().font_loads() > loads);
        // Reloading the fonts edits no theme.
        CHECK_FALSE(panel.working().has_value());
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("regression - phase4b tools-3 the list keeps out of the body's scrollbar, which a press there drags") {
        // The list filled the body's width over the overlay scrollbar's strip: a press there selected a row of the
        // list instead of taking the bar, and the list's own bar lay on the same strip.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        // A short panel: its body scrolls.
        const ImVec2 size(editor_ui_test::PANEL_SIZE.x, 420.0f);
        const auto settle = [&](int count) {
            for (int frame = 0; frame < count; ++frame) {
                draw_sized(editor, panel, scope, size);
            }
        };
        settle(3);
        const ImGuiWindow *body = editor_test::find_window_containing("##panel_content");
        REQUIRE(body != nullptr);
        REQUIRE(body->ScrollMax.y > 0.0f);
        REQUIRE(body->Scroll.y == 0.0f);
        const kit::record_item *list = item(theme_editor_panel::LIST_KEY);
        REQUIRE(list != nullptr);
        const f32 right = body->Pos.x + body->Size.x;
        const f32 inset = kit::current()->tokens().px(kit::metric::PAD_CONTROL);
        CHECK(list->bounds.max.x <= right - inset + 0.5f);
        CHECK(list->bounds.max.x <= right - ImGui::GetStyle().ScrollbarSize);
        // A press on the bar's strip beside the list's third row (not the selected one), dragged down: the body
        // scrolls, the selection stays.
        const std::string selected = panel.selected();
        const f32 row = kit::current()->tokens().px(kit::metric::ROW);
        // The middle of the bar's strip, where ImGui's scrollbar takes the pointer. The test's window floats, and its
        // resize border's hover would reach 4 px in over the bar: narrowed to 1 px, as a panel's edge at the
        // display's has none.
        ImGui::GetStyle().WindowBorderHoverPadding = 1.0f;
        const math::vec2 grab(right - ImGui::GetStyle().ScrollbarSize * 0.5f, list->bounds.min.y + row * 2.5f);
        scope.set_mouse(grab, false);
        settle(2);
        scope.set_mouse(grab, true);
        settle(2);
        scope.set_mouse(grab + math::vec2(0.0f, 120.0f), true);
        settle(3);
        scope.set_mouse(grab + math::vec2(0.0f, 120.0f), false);
        settle(2);
        CHECK(panel.selected() == selected);
        const ImGuiWindow *scrolled = editor_test::find_window_containing("##panel_content");
        REQUIRE(scrolled != nullptr);
        CHECK(scrolled->Scroll.y > 0.0f);
    }

    TEST_CASE("regression - phase4b tools-4 the Theme section's lines wrap into whole lines in a narrow panel") {
        // Each status line was one CAPTION note cut at the body's width, the rest only in a tooltip: a contrast
        // problem read "... has con..." at a 340 px dock.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        theme unreadable = *panel.working();
        unreadable.colours.text = unreadable.colours.panel;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), unreadable));
        REQUIRE_FALSE(panel.problems().empty());
        for (int frame = 0; frame < 3; ++frame) {
            draw_sized(editor, panel, scope, ImVec2(340.0f, 1400.0f));
        }
        const kit::kit_context &kit = *kit::current();
        const kit::record_item *section = item("theme");
        REQUIRE(section != nullptr);
        REQUIRE(section->kind == kit::widget_kind::SECTION);
        const f32 body = section->bounds.width() - 2.0f * kit.tokens().px(kit::metric::PAD_CONTROL);
        // The Theme section's CAPTION lines in the error colour, until the next section.
        std::vector<std::string_view> lines = {};
        const std::span<const kit::record_item> items = record().items();
        const usize start = static_cast<usize>(section - items.data());
        for (usize index = start + 1; index < items.size(); ++index) {
            if (items[index].kind == kit::widget_kind::SECTION) {
                break;
            }
            if (items[index].kind == kit::widget_kind::LABEL && items[index].role == kit::type_role::CAPTION &&
              items[index].text == kit::colour_token::ERR) {
                lines.push_back(record().text_of(items[index]));
            }
        }
        // Every line whole inside the body; some problem took more than one.
        REQUIRE_FALSE(lines.empty());
        for (const std::string_view line : lines) {
            CAPTURE(line);
            CHECK(kit.metrics().measure(kit::type_role::CAPTION, line).x <= body + 0.5f);
        }
        CHECK(lines.size() > panel.problems().size());
        std::string joined = {};
        for (const std::string_view line : lines) {
            joined += joined.empty() ? "" : " ";
            joined += line;
        }
        for (const theme_problem &problem : panel.problems()) {
            CAPTURE(to_string(problem));
            CHECK(joined.find(to_string(problem)) != std::string::npos);
        }
    }

    TEST_CASE("regression - phase4b tools-11 a problem marks the field of the fill it is about, never its kind") {
        // A fill's mark covered every path under it: the status text's contrast problem and one stop's position marked
        // the kind dropdown, and the stop editor, which holds the stop at fault, carried none.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Aurora"));
        frames(editor, panel, scope, 2);
        toggle_section(editor, panel, scope, "colours");
        // Clean: no mark anywhere in the chrome.
        CHECK(item_after("status", kit::widget_kind::DROPDOWN)->line != kit::colour_token::ERR);
        CHECK(item_after("title", kit::widget_kind::COLOUR_SLIDER)->line != kit::colour_token::ERR);
        theme broken = *panel.working();
        // The status text in the colour of the status fill's first stop (1:1), and the title's last stop past 1.
        broken.chrome.statusText = broken.chrome.status.stops.front().colour;
        broken.chrome.title.stops.back().position = 1.5f;
        CONJURE_REQUIRE_OK(panel.edit(editor.context(), broken));
        frames(editor, panel, scope, 2);
        bool textProblem = false;
        bool stopProblem = false;
        for (const theme_problem &problem : panel.problems()) {
            textProblem = textProblem || problem.path == "chrome.status.text";
            stopProblem = stopProblem || problem.path == "chrome.title.linear.stops[3]";
        }
        REQUIRE(textProblem);
        REQUIRE(stopProblem);
        // The status text's swatch is marked, the status fill's kind not.
        CHECK(item_after("status_text", kit::widget_kind::COLOUR_SWATCH)->line == kit::colour_token::ERR);
        CHECK(item_after("status", kit::widget_kind::DROPDOWN)->line != kit::colour_token::ERR);
        // The title's stop editor is marked (its bar's edge), its kind not.
        CHECK(item_after("title", kit::widget_kind::COLOUR_SLIDER)->line == kit::colour_token::ERR);
        CHECK(item_after("title", kit::widget_kind::DROPDOWN)->line != kit::colour_token::ERR);
        // A fill with no problem of its own carries no mark.
        CHECK(item_after("viewportBackdrop", kit::widget_kind::DROPDOWN)->line != kit::colour_token::ERR);
    }
}

// Phase 5: the v11 images' Theme editor findings F, G and H

namespace {
    /// <summary>
    /// The widths of the glyphs drawn in 'colour' inside 'area', over every window of the frame: quads of four
    /// vertices of the colour that sample the font atlas (not its white pixel), top edge first.
    /// </summary>
    [[nodiscard]] std::vector<f32> glyph_widths_in(const kit::rect &area, const theme_colour &colour) {
        const ImU32 packed = editor_test::packed_colour(colour);
        const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
        std::vector<f32> widths = {};
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->DrawList == nullptr) {
                continue;
            }
            const ImVector<ImDrawVert> &vertices = window->DrawList->VtxBuffer;
            for (int index = 0; index + 3 < vertices.Size; ++index) {
                bool quad = true;
                for (int corner = 0; corner < 4; ++corner) {
                    const ImDrawVert &vertex = vertices[index + corner];
                    const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
                      vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                    const bool glyph = vertex.uv.x != white.x || vertex.uv.y != white.y;
                    quad = quad && vertex.col == packed && inside && glyph;
                }
                if (!quad || vertices[index].pos.y != vertices[index + 1].pos.y) {
                    continue;
                }
                widths.push_back(vertices[index + 1].pos.x - vertices[index].pos.x);
                index += 3;
            }
        }
        return widths;
    }

    /// <summary>
    /// The label of the last frame's first property row keyed 'key'; "" when none was drawn.
    /// </summary>
    [[nodiscard]] std::string row_label(std::string_view key) {
        for (const kit::record_item &each : record().items()) {
            if (each.kind == kit::widget_kind::PROPERTY_ROW && record().key_of(each) == key) {
                return std::string(record().text_of(each));
            }
        }
        return {};
    }
}

TEST_SUITE("editor/ui/panels/theme_editor_panel") {
    TEST_CASE("regression - phase5 images F the label slot widens to the editor's labels, as the Profiler's") {
        // The v11 images: the slot stayed the kit's 78 px, so "viewportBackdrop" read "viewport...". It is the widest
        // label the editor draws (a fill's group after its chevron, a fill's rows one depth in), as long as the values
        // keep 190 px. The keys read as words since the v12 images ("Viewport backdrop").
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory directory = {};
        uiKit.load_fonts(directory.path() / "fonts");
        theme_editor_panel panel = {};
        panel.set_open(true);
        const kit::kit_context &kit = uiKit.kit();
        const kit::token_set &tokens = kit.tokens();
        const f32 slot = theme_editor_panel::label_slot(kit);
        const f32 indent = tokens.px(kit::metric::ICON_TINY) + tokens.px(kit::metric::GAP_ICON_TEXT);
        CHECK(kit::property_label_width(slot, tokens) > kit::property_label_width(0.0f, tokens));
        const f32 backdrop = kit.metrics().measure(kit::type_role::BODY, "Viewport backdrop").x;
        CHECK(slot * tokens.scale >= backdrop + indent);
        for (const theme_colour_role &role : theme_colour_roles()) {
            CAPTURE(role.name);
            const std::string title = theme_editor_panel::key_title(role.name);
            CHECK(slot * tokens.scale >= kit.metrics().measure(kit::type_role::BODY, title).x);
        }
        for (const std::string_view key : {"statusText", "gridMajor"}) {
            CAPTURE(key);
            const std::string title = theme_editor_panel::key_title(key);
            CHECK(slot * tokens.scale >= kit.metrics().measure(kit::type_role::BODY, title).x);
        }
        // Drawn 600 wide: the Name row's field starts after that slot.
        for (int frame = 0; frame < 3; ++frame) {
            draw_sized(editor, panel, scope, ImVec2(600.0f, 3800.0f));
        }
        const kit::record_item *row = nullptr;
        for (const kit::record_item &each : record().items()) {
            if (each.kind == kit::widget_kind::PROPERTY_ROW && record().key_of(each) == theme_editor_panel::NAME_KEY) {
                row = &each;
            }
        }
        REQUIRE(row != nullptr);
        const kit::record_item *name = item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD);
        REQUIRE(name != nullptr);
        // editor UX round 2, item 14: the rows' slots take no pin-column choice (no row keeps a pin slot).
        const kit::property_row_slots slots = kit::arrange_property_row(row->bounds, tokens, slot);
        CHECK(name->bounds.min.x == doctest::Approx(slots.values.min.x));
        CHECK(slots.label.width() >= backdrop + indent);
        // At the inspector's 340 px the values keep their 190 px.
        for (int frame = 0; frame < 3; ++frame) {
            draw_sized(editor, panel, scope, ImVec2(340.0f, 3800.0f));
        }
        const kit::record_item *narrow = item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD);
        REQUIRE(narrow != nullptr);
        CHECK(narrow->bounds.width() >= kit::PROPERTY_VALUES_WIDTH - 0.5f);
    }

    TEST_CASE("theme_editor_panel - a section's divider shows at rest, drags its section's rows and is kept on "
      "reopen") {
        // #327, the owner's failed Inspector check (form 17c): Project Settings, Themes, and Profiler resize as the
        // Inspector does, and the divider shows at rest. His round 5 look made the width and the line per section:
        // "I think width should be per component, a single line running from the header bar to the bottom of it's
        // panel, so you can then resize individual components rather than the whole inspector."
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        theme_editor_panel panel = {};
        panel.set_open(true);
        const std::function<void()> frame = [&] {
            draw_sized(editor, panel, scope, ImVec2(600.0f, 3800.0f));
        };
        for (int index = 0; index < 3; ++index) {
            frame();
        }
        const kit::token_set &tokens = uiKit.kit().tokens();
        // Where the Name row's values and the text colour row's values begin.
        const auto name_at = []() -> f32 {
            const kit::record_item *field = item_after(theme_editor_panel::NAME_KEY, kit::widget_kind::TEXT_FIELD);
            REQUIRE(field != nullptr);
            return field->bounds.min.x;
        };
        const auto text_at = []() -> f32 {
            const kit::record_item *swatch = item_after("text", kit::widget_kind::COLOUR_SWATCH);
            REQUIRE(swatch != nullptr);
            return swatch->bounds.min.x;
        };
        kit::rect row = {};
        for (const kit::record_item &each : record().items()) {
            if (each.kind == kit::widget_kind::PROPERTY_ROW && record().key_of(each) == theme_editor_panel::NAME_KEY) {
                row = each.bounds;
            }
        }
        REQUIRE(row.height() > 0.0f);
        const f32 start = name_at();
        const f32 colour = text_at();
        const f32 gap = kit_test::label_gap(tokens);
        const kit::rect divider{math::vec2(start - gap, row.min.y), math::vec2(start, row.max.y)};
        // The Theme section's span, from its header's bottom to the next header.
        kit::rect theme = {};
        f32 below = FLT_MAX;
        for (const kit::record_item &each : record().items()) {
            if (each.kind != kit::widget_kind::SECTION) {
                continue;
            }
            if (record().key_of(each) == "theme") {
                theme = each.bounds;
            } else if (theme.height() > 0.0f && each.bounds.min.y > theme.max.y) {
                below = std::min(below, each.bounds.min.y);
            }
        }
        REQUIRE(theme.height() > 0.0f);
        // One 1 px line2 line down the gap through the Theme section's rows (the owner's round 4 look changed this
        // test's per-row rule to one line; his round 5 look made it the section's own, line2 under the pointer too:
        // "Keep the line using the dark accent colour, I don't like the changing hovered or clicked.").
        const auto runs = [&tokens, &divider, &theme, below](kit::colour_token token) {
            std::vector<kit::rect> found = editor_test::drawn_runs(
              "Themes/##panel_content",
              tokens.colour(token),
              divider.min.x,
              divider.max.x
            );
            std::erase_if(found, [&theme, below](const kit::rect &run) {
                return !(run.max.y > theme.min.y && run.min.y < below);
            });
            return found;
        };
        const std::vector<kit::rect> rest = runs(kit::colour_token::LINE2);
        REQUIRE_FALSE(rest.empty());
        CHECK(rest.front().width() == 1.0f);
        CHECK(rest.back().max.y < below);
        bool throughRow = false;
        for (const kit::rect &run : rest) {
            CHECK(run.min.y >= theme.max.y);
            throughRow = throughRow || (run.min.y <= row.min.y && run.max.y >= row.max.y);
        }
        CHECK(throughRow);
        // Under the pointer: the resize arrows, and the line still line2.
        const math::vec2 from(start - gap * 0.5f, row.centre().y);
        scope.set_mouse(from, false);
        frame();
        frame();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const std::vector<kit::rect> lit = runs(kit::colour_token::LINE2);
        REQUIRE(lit.size() == rest.size());
        CHECK(lit.front().min.y == rest.front().min.y);
        CHECK(lit.back().max.y == rest.back().max.y);
        CHECK(runs(kit::colour_token::FAINT).empty());
        CHECK(runs(kit::colour_token::ACCENT).empty());
        // Dragged 20 px left, the Theme section's values begin 20 px sooner; the Colours section's stay.
        editor_ui_test::drag_with_mouse(from, from - math::vec2(20.0f, 0.0f), frame);
        CHECK(name_at() == start - 20.0f);
        CHECK(text_at() == colour);
        // Closed and opened again, the panel keeps the split.
        panel.set_open(false);
        frame();
        panel.set_open(true);
        frame();
        frame();
        CHECK(name_at() == start - 20.0f);
        // A double click gives the widest label its slot back.
        editor_ui_test::double_click(from - math::vec2(20.0f, 0.0f), frame);
        CHECK(name_at() == start);
    }

    TEST_CASE("theme_editor_panel - a dragged Chrome section cuts its own labels, which show whole under the pointer, "
      "the Colours section's are not cut") {
        // C1 round 5: each section keeps its own label width (the owner: "so you can then resize individual
        // components rather than the whole inspector"), so a file row's label follows its own section's slot. A cut
        // one led its row's tooltip until 2026-12-25; since then it shows whole in place (#399).
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory directory = {};
        uiKit.load_fonts(directory.path() / "fonts");
        theme_editor_panel panel = {};
        panel.set_open(true);
        const ImVec2 size(600.0f, 3800.0f);
        const std::function<void()> frame = [&] {
            draw_sized(editor, panel, scope, size);
        };
        const auto settle = [&](int count) {
            for (int index = 0; index < count; ++index) {
                frame();
            }
        };
        panel.select(editor.context(), "Aurora");
        settle(3);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const auto row_of = [](std::string_view key) {
            for (const kit::record_item &each : record().items()) {
                const bool row = each.kind == kit::widget_kind::PROPERTY_ROW ||
                  each.kind == kit::widget_kind::PROPERTY_GROUP;
                if (row && record().key_of(each) == key) {
                    return each.bounds;
                }
            }
            FAIL("no row " << key);
            return kit::rect{};
        };
        const auto tooltip_shows = [](std::string_view text) {
            for (const kit::record_item &each : record().items()) {
                if (each.kind == kit::widget_kind::LABEL && record().text_of(each) == text) {
                    return true;
                }
            }
            return false;
        };
        const auto rest_on = [&](std::string_view key) {
            const kit::rect bounds = row_of(key);
            scope.set_mouse(math::vec2(bounds.min.x + 40.0f, bounds.centre().y), false);
            settle(40);
        };
        // The Chrome section's status text row's divider dragged to the least.
        const kit::record_item *channels = item_after("status_text", kit::widget_kind::VECTOR_FIELD);
        REQUIRE(channels != nullptr);
        const f32 gap = kit_test::label_gap(tokens);
        const math::vec2 from(channels->bounds.min.x - gap * 0.5f, row_of("status_text").centre().y);
        editor_ui_test::drag_with_mouse(from, from - math::vec2(1000.0f, 0.0f), frame);
        settle(2);
        rest_on("viewportBackdrop");
        CHECK(tooltip_shows("chrome.viewportBackdrop in the theme file"));
        const kit::record_item *revealed = record().find(kit::detail::LABEL_REVEAL_KEY);
        REQUIRE(revealed != nullptr);
        CHECK(record().text_of(*revealed) == "Viewport backdrop");
        rest_on("accentSoft");
        CHECK(tooltip_shows("colours.accentSoft in the theme file"));
        CHECK(record().find(kit::detail::LABEL_REVEAL_KEY) == nullptr);
        scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
        settle(2);
    }

    TEST_CASE("regression - phase5 images G H a fill's rows in words, one state line, sentences in BODY") {
        // The v11 images: a fill's rows read "kind", "angle", "stops" and "colour" beside "UI font" and "Size"; the
        // Theme section said "Editing Midnight copy: Save replaces its file." and then "Editing Midnight copy,
        // unsaved changes"; "File: Built-in, read-only" was a sentence in MONO, and the path fields' placeholders too.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory directory = {};
        uiKit.load_fonts(directory.path() / "fonts");
        theme_editor_panel panel = {};
        panel.set_open(true);
        const auto settle = [&] {
            for (int frame = 0; frame < 3; ++frame) {
                draw_sized(editor, panel, scope, ImVec2(600.0f, 3800.0f));
            }
        };
        // Aurora's fills hold all three kinds: a linear title, a flat toolbar and a radial backdrop.
        panel.select(editor.context(), "Aurora");
        settle();
        CHECK(row_label("kind") == "Kind");
        CHECK(row_label("angle") == "Angle");
        CHECK(row_label("stops") == "Stops");
        CHECK(row_label("colour") == "Colour");
        CHECK(row_label("centre") == "Centre");
        // The colour roles read as words too (the v12 images).
        CHECK(row_label("accentSoft") == "Accent soft");

        // A built-in's File is a sentence: BODY (the test fonts' UI glyphs are under 8 px, the code font's over 10).
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::record_item *file = item_after("file", kit::widget_kind::LABEL);
        REQUIRE(file != nullptr);
        CHECK(record().text_of(*file) == "Built-in, read-only");
        CHECK(file->role == kit::type_role::BODY);
        // The path fields' placeholders are sentences in BODY, as the Assets import field's.
        for (const std::string_view key : {theme_editor_panel::IMPORT_PATH_KEY, theme_editor_panel::EXPORT_PATH_KEY}) {
            CAPTURE(key);
            const kit::record_item *field = record().find("##" + std::string(key));
            REQUIRE(field != nullptr);
            const std::vector<f32> hint = glyph_widths_in(field->bounds, tokens.colour(kit::colour_token::FAINT));
            REQUIRE_FALSE(hint.empty());
            CHECK(std::all_of(hint.begin(), hint.end(), [](f32 width) {
                return width < 8.0f;
            }));
        }

        // Duplicate: one line says what is edited; the action's own line says only what Save does.
        CONJURE_REQUIRE_OK(panel.duplicate(editor.context(), "Midnight"));
        CHECK(panel.message() == "A copy of Midnight: Save keeps it as a user theme.");
        settle();
        usize editing = 0;
        for (const kit::record_item &each : record().items()) {
            editing += each.kind == kit::widget_kind::LABEL && record().text_of(each).starts_with("Editing") ? 1u : 0u;
        }
        CHECK(editing == 1);
        // Saved and edited: still one, and the file name, now code, in MONO.
        CONJURE_REQUIRE_OK(panel.save(editor.context()));
        CONJURE_REQUIRE_OK(panel.start_editing(editor.context(), "Midnight copy"));
        CHECK(panel.message() == "Save replaces the theme's file.");
        settle();
        editing = 0;
        for (const kit::record_item &each : record().items()) {
            editing += each.kind == kit::widget_kind::LABEL && record().text_of(each).starts_with("Editing") ? 1u : 0u;
        }
        CHECK(editing == 1);
        const kit::record_item *saved = item_after("file", kit::widget_kind::LABEL);
        REQUIRE(saved != nullptr);
        CHECK(record().text_of(*saved).ends_with(".conjure-theme.json"));
        CHECK(saved->role == kit::type_role::MONO);
    }
}

TEST_SUITE("editor/ui/panels/theme_editor_panel") {
    TEST_CASE("regression - phase5 images v12-5 colour roles and fills read as words, the file's key in the tooltip") {
        // The v12 images: the colour roles and the fills kept the file's camelCase keys (accentSoft, viewportBackdrop,
        // statusText, gridMajor) in the grid beside sentence-case rows (Kind, Colour, UI font, Rounding). They read as
        // sentence words now, one way across the grid, and a row's tooltip names the key in the file (decided; the
        // owner may overrule).
        CHECK(theme_editor_panel::key_title("accentSoft") == "Accent soft");
        CHECK(theme_editor_panel::key_title("viewportBackdrop") == "Viewport backdrop");
        CHECK(theme_editor_panel::key_title("statusText") == "Status text");
        CHECK(theme_editor_panel::key_title("gridMajor") == "Grid major");
        CHECK(theme_editor_panel::key_title("controlLine") == "Control line");
        CHECK(theme_editor_panel::key_title("panel") == "Panel");
        // Keys sentence words cannot split.
        CHECK(theme_editor_panel::key_title("tabbar") == "Tab bar");
        CHECK(theme_editor_panel::key_title("line2") == "Line 2");

        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 4000.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory directory = {};
        uiKit.load_fonts(directory.path() / "fonts");
        theme_editor_panel panel = {};
        panel.set_open(true);
        const auto settle = [&](const ImVec2 &size, int count) {
            for (int frame = 0; frame < count; ++frame) {
                draw_sized(editor, panel, scope, size);
            }
        };
        panel.select(editor.context(), "Aurora");
        settle(ImVec2(600.0f, 3800.0f), 3);
        // Every colour role's row, the status text's and the grid colours' read as their keys' words.
        for (const theme_colour_role &role : theme_colour_roles()) {
            CAPTURE(role.name);
            CHECK(row_label(role.name) == theme_editor_panel::key_title(role.name));
        }
        CHECK(row_label("tabbar") == "Tab bar");
        CHECK(row_label("line2") == "Line 2");
        CHECK(row_label("status_text") == "Status text");
        CHECK(row_label("grid") == "Grid");
        CHECK(row_label("grid_major") == "Grid major");
        // A fill's group too, its kind after the words.
        const kit::record_item *backdrop = item("viewportBackdrop");
        REQUIRE(backdrop != nullptr);
        CHECK(backdrop->kind == kit::widget_kind::PROPERTY_GROUP);
        CHECK(record().text_of(*backdrop).starts_with("Viewport backdrop"));
        // No row or group of the grid shows a camelCase key any more.
        for (const kit::record_item &each : record().items()) {
            const bool row = each.kind == kit::widget_kind::PROPERTY_ROW ||
              each.kind == kit::widget_kind::PROPERTY_GROUP;
            if (!row) {
                continue;
            }
            const std::string_view text = record().text_of(each);
            CAPTURE(text);
            for (usize index = 1; index < text.size(); ++index) {
                const bool camel = text[index - 1] >= 'a' && text[index - 1] <= 'z' && text[index] >= 'A' &&
                  text[index] <= 'Z';
                CHECK_FALSE(camel);
            }
        }

        // Resting on a row names its key in the theme file; on a fill's group, the fill's.
        const auto rest_on = [&](std::string_view key, const ImVec2 &size) {
            const kit::record_item *target = nullptr;
            for (const kit::record_item &each : record().items()) {
                const bool row = each.kind == kit::widget_kind::PROPERTY_ROW ||
                  each.kind == kit::widget_kind::PROPERTY_GROUP;
                if (target == nullptr && row && record().key_of(each) == key) {
                    target = &each;
                }
            }
            REQUIRE(target != nullptr);
            const kit::rect bounds = target->bounds;
            scope.set_mouse(math::vec2(bounds.min.x + 40.0f, bounds.centre().y), false);
            settle(size, 40);
        };
        const auto tooltip_shows = [](std::string_view text) {
            for (const kit::record_item &each : record().items()) {
                if (each.kind == kit::widget_kind::LABEL && record().text_of(each) == text) {
                    return true;
                }
            }
            return false;
        };
        rest_on("accentSoft", ImVec2(600.0f, 3800.0f));
        CHECK(tooltip_shows("colours.accentSoft in the theme file"));
        rest_on("status_text", ImVec2(600.0f, 3800.0f));
        CHECK(tooltip_shows("chrome.status.text in the theme file"));
        rest_on("viewportBackdrop", ImVec2(600.0f, 3800.0f));
        CHECK(tooltip_shows("chrome.viewportBackdrop in the theme file"));
        // Where the slot cuts a label (a narrow panel), the label shows whole in place (#399) and the tooltip still
        // names its key alone.
        settle(ImVec2(220.0f, 3800.0f), 3);
        rest_on("viewportBackdrop", ImVec2(220.0f, 3800.0f));
        CHECK(tooltip_shows("chrome.viewportBackdrop in the theme file"));
        const kit::record_item *revealed = record().find(kit::detail::LABEL_REVEAL_KEY);
        REQUIRE(revealed != nullptr);
        CHECK(record().text_of(*revealed) == "Viewport backdrop");
        scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
        settle(ImVec2(600.0f, 3800.0f), 2);
    }
}
