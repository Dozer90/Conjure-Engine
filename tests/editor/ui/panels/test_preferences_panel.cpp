#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "editor/core/property_help.h"
#include "editor/kit/typography.h"
#include "editor/ui/settings_window.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/preferences_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/engine_config.h"
#include "conjure/platform/motion.h"
#include "conjure/rhi/backend.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// preferences_panel.h (docs/design/04_editor.md 3.14): a row for every preference, on its page; one edit is one request
// with the one member that changed, saved at once; a refused edit changes nothing and says why; Undo History's line
// about what a change needs; the search over every page; and what a settings file that cannot be written does.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<std::string_view, 6> PAGES = {
        preferences_panel::GRAPHICS_PAGE, preferences_panel::SCENE_VIEW_PAGE, preferences_panel::INSPECTOR_PAGE,
        preferences_panel::UNDO_HISTORY_PAGE, preferences_panel::THEMES_PAGE, preferences_panel::CODE_FONT_PAGE,
    };

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// Stands in for the UI layer, which the theme commands ask for: the active theme is a windowed editor's.
    /// </summary>
    class silent_host final : public editor_ui_host {
        public:
            silent_host() = default;
            ~silent_host() override = default;

        public:
            void request_layout_reset() override {}

            void request_theme_refresh() override {}
    };

    /// <summary>
    /// The Preferences window over an editor, drawn at its own size.
    /// </summary>
    struct preferences_view {
        editor_test::headless_editor editor;
        preferences_panel panel = {};
        imgui_frame_scope scope{math::vec2(1280.0f, 800.0f)};
        editor_test::ui_kit uiKit;

        explicit preferences_view(const editor_test::headless_editor_options &options = {}) :
            editor(options) {
            draw();
        }

        void draw(int count = 3) {
            for (int frame = 0; frame < count; ++frame) {
                panel.update(editor.context());
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    panel.draw(editor.context());
                }
                scope.end_frame();
            }
        }

        /// <summary>
        /// 'count' frames of the window as narrow as it goes, and tall enough to show its page whole.
        /// </summary>
        void least_width(int count) {
            for (int frame = 0; frame < count; ++frame) {
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    const f32 width = kit::OWN_WINDOW_LEAST.x * uiKit.kit().tokens().scale;
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(width, 800.0f), ImGuiCond_Always);
                    panel.draw(editor.context());
                }
                scope.end_frame();
            }
        }

        void show(std::string_view page) {
            panel.show_page(page);
            draw();
        }

        [[nodiscard]] const editor_user_settings &settings() {
            return editor.context().user_settings();
        }

        [[nodiscard]] editor_user_settings saved() const {
            return load_user_settings(editor.user_config_directory()).settings;
        }

        /// <summary>
        /// The record index of the row keyed 'key', or the count of items when the last frame drew none.
        /// </summary>
        [[nodiscard]] static usize row_index(std::string_view key) {
            const std::span<const kit::record_item> items = record().items();
            for (usize index = 0; index < items.size(); ++index) {
                if (items[index].kind == kit::widget_kind::PROPERTY_ROW && record().key_of(items[index]) == key) {
                    return index;
                }
            }
            return items.size();
        }

        [[nodiscard]] static bool has_row(std::string_view key) {
            return row_index(key) < record().items().size();
        }

        /// <summary>
        /// The widget of this kind in the row keyed 'key'; REQUIREd to be drawn.
        /// </summary>
        [[nodiscard]] static const kit::record_item &field_in(std::string_view key, kit::widget_kind kind) {
            const std::span<const kit::record_item> items = record().items();
            const usize row = row_index(key);
            REQUIRE_MESSAGE(row < items.size(), key);
            for (usize index = row + 1; index < items.size(); ++index) {
                if (items[index].kind == kit::widget_kind::PROPERTY_ROW) {
                    break;
                }
                if (items[index].kind == kind) {
                    return items[index];
                }
            }
            FAIL("no field in " << key);
            return items[row];
        }

        void press(const kit::record_item &item) {
            ImGui::ActivateItemByID(item.id);
            draw();
        }

        void toggle(std::string_view key) {
            press(field_in(key, kit::widget_kind::CHECKBOX));
        }

        void choose(std::string_view key, std::string_view option) {
            press(field_in(key, kit::widget_kind::DROPDOWN));
            const kit::record_item *row = nullptr;
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::LIST_ROW && record().text_of(item) == option) {
                    row = &item;
                }
            }
            REQUIRE_MESSAGE(row != nullptr, option);
            press(*row);
        }

        /// <summary>
        /// Replaces the number of the row as the keyboard does, without ending the edit.
        /// </summary>
        void type(std::string_view key, const char *text) {
            const u32 field = field_in(key, kit::widget_kind::NUMBER_FIELD).id;
            ImGuiIO &io = ImGui::GetIO();
            ImGui::ActivateItemByID(field);
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            draw(2);
            REQUIRE(ImGui::GetActiveID() == field);
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_A, true);
            draw(1);
            io.AddKeyEvent(ImGuiKey_A, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(text);
            draw(1);
        }

        void press_key(ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            draw(1);
            ImGui::GetIO().AddKeyEvent(key, false);
            draw(2);
        }

        [[nodiscard]] static bool label_holds(std::string_view text) {
            const std::span<const kit::record_item> items = record().items();
            return std::any_of(items.begin(), items.end(), [text](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL &&
                  record().text_of(item).find(text) != std::string_view::npos;
            });
        }

        /// <summary>
        /// The pages in the list, by key.
        /// </summary>
        [[nodiscard]] static std::vector<std::string> pages() {
            std::vector<std::string> keys = {};
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::NAV_ROW) {
                    keys.emplace_back(record().key_of(item));
                }
            }
            return keys;
        }
    };
}

TEST_SUITE("editor/ui/panels/preferences_panel") {

    TEST_CASE("preferences_panel - every preference has a row, and every row a help text") {
        preferences_view view{};
        CHECK(view.panel.title() == "Preferences");
        std::vector<std::string> missing = {};
        const core::json::document stored = view.editor.ok("editor.preferences.get");
        for (const auto [key, value] : stored.root().members()) {
            (void) value;
            missing.emplace_back(key);
        }
        // The size of the UI has no control in the editor. The previews of the Game tab are in the menu there.
        for (const std::string_view elsewhere : {"uiScale", "gameShape", "gameShapes"}) {
            CHECK(std::erase(missing, elsewhere) == 1);
        }
        REQUIRE(missing.size() > 8);
        const std::vector<std::string> expected(PAGES.begin(), PAGES.end());
        CHECK(view.pages() == expected);
        for (const std::string_view page : PAGES) {
            CAPTURE(page);
            view.show(page);
            CHECK(record().find(page) != nullptr);
            std::erase_if(missing, [](const std::string &key) {
                return preferences_view::has_row(key) && !help::preference_text(key).empty();
            });
        }
        CHECK(missing == std::vector<std::string>{});
    }

    TEST_CASE("preferences_panel - at the window's least size each box selection card is whole inside its page") {
        preferences_view view{};
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            view.uiKit.kit().apply_theme(view.editor.context().themes().active(), scale);
            view.panel.show_page(preferences_panel::SCENE_VIEW_PAGE);
            view.least_width(3);
            const kit::rect row = record().items()[preferences_view::row_index("boxSelection")].bounds;
            f32 end = row.min.y;
            for (const std::string_view key : {"intersect", "origin", "encompass"}) {
                CAPTURE(key);
                const kit::record_item &card = CONJURE_REQUIRE_NOT_NULL(record().find(key));
                CHECK(card.bounds.width() == kit::CHOICE_CARD_WIDTH * scale);
                CHECK(card.bounds.min.x >= row.min.x + kit::PAGE_LABEL * scale);
                CHECK(card.bounds.max.x <= row.max.x);
                CHECK(card.bounds.min.y >= end);
                end = card.bounds.max.y;
            }
            // The row is as tall as its cards: the next one is under them.
            CHECK(end <= row.max.y);
            CHECK(record().items()[preferences_view::row_index("matchGameExposure")].bounds.min.y >= row.max.y);
        }
    }

    TEST_CASE("preferences_panel - the cards move, and stand still where the system asks for less motion") {
        preferences_view view{};
        view.show(preferences_panel::SCENE_VIEW_PAGE);
        // Where each card's picture was drawn, as the vertices inside it.
        const auto pictures = [] {
            std::vector<math::vec2> points = {};
            const ImDrawData *drawn = ImGui::GetDrawData();
            REQUIRE(drawn != nullptr);
            for (const std::string_view key : {"intersect", "origin", "encompass"}) {
                const kit::rect card = CONJURE_REQUIRE_NOT_NULL(record().find(key)).bounds;
                const kit::rect picture = kit::choice_card_picture(card, kit::current()->tokens());
                for (const ImDrawList *list : drawn->CmdLists) {
                    for (const ImDrawVert &vertex : list->VtxBuffer) {
                        if (picture.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                            points.emplace_back(vertex.pos.x, vertex.pos.y);
                        }
                    }
                }
            }
            return points;
        };
        // The box has started to grow after a second, and has not reached its end.
        view.draw(60);
        const std::vector<math::vec2> before = pictures();
        view.draw(10);
        REQUIRE_FALSE(before.empty());
        CHECK((pictures() == before) == platform::reduced_motion());
    }

    TEST_CASE("preferences_panel - it works without a project") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        preferences_view view(options);
        REQUIRE_FALSE(view.editor.context().has_project());
        view.show(preferences_panel::SCENE_VIEW_PAGE);
        view.toggle("matchGameExposure");
        CHECK_FALSE(view.settings().matchGameExposure);
        CHECK_FALSE(view.saved().matchGameExposure);
    }

    TEST_CASE("preferences_panel - a choice is saved at once, with only the member that changed") {
        preferences_view view{};
        // Another editor has written a preference since this one started.
        CONJURE_REQUIRE_OK(update_user_settings(view.editor.user_config_directory(), [](editor_user_settings &state) {
            state.undoSteps = 321;
        }));
        SUBCASE("GPU validation") {
            view.show(preferences_panel::GRAPHICS_PAGE);
            view.choose("gpuValidation", "Debug layer");
            CHECK(view.settings().gpuValidation == engine::gpu_validation_level::DEBUG_LAYER);
            CHECK(view.saved().gpuValidation == engine::gpu_validation_level::DEBUG_LAYER);
        }
        SUBCASE("Rotation and Colour, each by itself") {
            view.show(preferences_panel::INSPECTOR_PAGE);
            view.choose("rotationForm", "Quaternion");
            CHECK(view.saved().rotationForm == "quaternion");
            CHECK(view.saved().colourForm == "rgba");
            view.choose("colourForm", "HSVA");
            CHECK(view.settings().rotationForm == "quaternion");
            CHECK(view.saved().colourForm == "hsva");
            CHECK(view.saved().valueForms.empty());
        }
        SUBCASE("Warn when Undo isn't possible") {
            view.show(preferences_panel::UNDO_HISTORY_PAGE);
            view.toggle("warnUnrecorded");
            CHECK_FALSE(view.settings().warnUnrecorded);
            CHECK_FALSE(view.saved().warnUnrecorded);
            view.toggle("warnUnrecorded");
            CHECK(view.saved().warnUnrecorded);
        }
        SUBCASE("Box selection, by its cards") {
            view.show(preferences_panel::SCENE_VIEW_PAGE);
            REQUIRE(view.settings().boxSelection == box_selection::ENCOMPASS);
            view.press(CONJURE_REQUIRE_NOT_NULL(record().find("origin")));
            CHECK(view.settings().boxSelection == box_selection::ORIGIN);
            CHECK(view.saved().boxSelection == box_selection::ORIGIN);
            CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("origin")).line == kit::colour_token::ACCENT);
            CHECK(CONJURE_REQUIRE_NOT_NULL(record().find("encompass")).line != kit::colour_token::ACCENT);
        }
        SUBCASE("Match game exposure") {
            view.show(preferences_panel::SCENE_VIEW_PAGE);
            view.toggle("matchGameExposure");
            CHECK_FALSE(view.settings().matchGameExposure);
            CHECK_FALSE(view.saved().matchGameExposure);
        }
        CHECK(view.saved().undoSteps == 321);
        CHECK(view.panel.last_error().empty());
    }

    TEST_CASE("preferences_panel - finding and saving Precise Intersect leaves the box style alone") {
        preferences_view view{};
        const auto &field = CONJURE_REQUIRE_NOT_NULL(record().find(std::format("##{}", settings_window::SEARCH_KEY)));
        ImGui::ActivateItemByID(field.id);
        view.draw(2);
        ImGui::GetIO().AddInputCharactersUTF8("sprite pixels");
        view.draw(2);
        CHECK(view.pages() == std::vector<std::string>{std::string(preferences_panel::SCENE_VIEW_PAGE)});
        REQUIRE(view.has_row("preciseIntersect"));
        CHECK_FALSE(view.has_row("matchGameExposure"));
        REQUIRE_FALSE(view.settings().preciseIntersect);
        view.toggle("preciseIntersect");
        CHECK(view.settings().preciseIntersect);
        CHECK(view.saved().preciseIntersect);
        CHECK(view.saved().boxSelection == box_selection::ENCOMPASS);
        view.toggle("preciseIntersect");
        CHECK_FALSE(view.saved().preciseIntersect);
    }

    TEST_CASE("preferences_panel - the backend list offers Auto and the backends of this build") {
        preferences_view view{};
        view.show(preferences_panel::GRAPHICS_PAGE);
        view.press(preferences_view::field_in("graphicsBackend", kit::widget_kind::DROPDOWN));
        std::vector<std::string> names = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LIST_ROW) {
                names.emplace_back(record().text_of(item));
            }
        }
        std::vector<std::string> expected = {"Auto"};
        if (rhi::is_backend_compiled(rhi::graphics_backend::D3D12)) {
            expected.emplace_back("D3D12");
        }
        if (rhi::is_backend_compiled(rhi::graphics_backend::VULKAN)) {
            expected.emplace_back("Vulkan");
        }
        CHECK(names == expected);
    }

    TEST_CASE("preferences_panel - Themes chooses a theme, and Edit Themes asks for the Themes panel once") {
        silent_host host = {};
        preferences_view view{};
        view.editor.context().set_ui_host(&host);
        view.show(preferences_panel::THEMES_PAGE);
        view.choose("activeTheme", "Aurora");
        CHECK(view.settings().activeTheme == "Aurora");
        CHECK(view.saved().activeTheme == "Aurora");
        CHECK_FALSE(view.panel.take_themes_request());
        // The button and the row it is in share a key.
        view.press(preferences_view::field_in(preferences_panel::EDIT_THEMES_KEY, kit::widget_kind::BUTTON));
        CHECK(view.panel.take_themes_request());
        CHECK_FALSE(view.panel.take_themes_request());
    }

    TEST_CASE("preferences_panel - the Edit Themes button holds its whole label at every UI scale") {
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        preferences_view view{};
        kit::kit_context &kit = view.uiKit.kit();
        REQUIRE(kit.applied_theme().has_value());
        const theme applied = *kit.applied_theme();
        for (const f32 scale : {1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f}) {
            CAPTURE(scale);
            kit.apply_theme(applied, scale);
            CONJURE_REQUIRE_OK(kit.type().try_rebuild(applied, scale, folders));
            kit.set_metrics(nullptr);
            view.show(preferences_panel::THEMES_PAGE);
            const auto &button = preferences_view::field_in(
              preferences_panel::EDIT_THEMES_KEY, kit::widget_kind::BUTTON
            );
            const std::string label(record().text_of(button));
            CHECK(label == "Edit Themes...");
            const kit::button_props props = {.label = label};
            CHECK(button.bounds.width() >= kit::measure(props, kit.metrics(), kit.tokens()).x);
        }
    }

    TEST_CASE("preferences_panel - Steps applies when its edit ends, and drops what no longer fits") {
        preferences_view view{};
        for (int index = 0; index < 20; ++index) {
            (void) view.editor.create_entity("Step");
        }
        view.show(preferences_panel::UNDO_HISTORY_PAGE);
        view.type("undoSteps", "16");
        CHECK(view.settings().undoSteps == DEFAULT_UNDO_STEPS);
        CHECK(view.editor.context().undo().size() == 20);
        SUBCASE("Enter") {
            view.press_key(ImGuiKey_Enter);
            CHECK(view.settings().undoSteps == 16);
            CHECK(view.saved().undoSteps == 16);
            CHECK(view.editor.context().undo().size() == 16);
        }
        SUBCASE("Escape") {
            view.press_key(ImGuiKey_Escape);
            CHECK(view.settings().undoSteps == DEFAULT_UNDO_STEPS);
            CHECK(view.editor.context().undo().size() == 20);
        }
    }

    TEST_CASE("preferences_panel - Size in GB writes whole MiB, and nothing until it is edited") {
        preferences_view view{};
        editor_user_settings other = {};
        // The field shows it as 0.979 GB, which is 1002 MiB.
        other.undoSizeMib = 1003;
        CONJURE_REQUIRE_OK(save_user_settings(view.editor.user_config_directory(), other));
        view.editor.context().user_settings().undoSizeMib = 1003;
        view.show(preferences_panel::UNDO_HISTORY_PAGE);
        view.press(preferences_view::field_in("undoSizeMib", kit::widget_kind::NUMBER_FIELD));
        view.press_key(ImGuiKey_Enter);
        view.press_key(ImGuiKey_Escape);
        CHECK(view.settings().undoSizeMib == 1003);
        CHECK(view.saved().undoSizeMib == 1003);
        view.type("undoSizeMib", "8");
        view.press_key(ImGuiKey_Enter);
        CHECK(view.settings().undoSizeMib == 8192);
        CHECK(view.saved().undoSizeMib == 8192);
        view.type("undoSizeMib", "0.5");
        view.press_key(ImGuiKey_Enter);
        CHECK(view.saved().undoSizeMib == 512);
        CHECK(view.panel.last_error().empty());
    }

    TEST_CASE("regression - F756 a limit that is no number changes nothing and says what the field takes") {
        preferences_view view{};
        view.show(preferences_panel::UNDO_HISTORY_PAGE);
        std::string_view row = "undoSizeMib";
        std::string_view problem = "Size takes a number of GB from 0.0625 to 64.";
        const char *good = "8";
        SUBCASE("Size") {
        }
        SUBCASE("Steps") {
            row = "undoSteps";
            problem = "Steps takes a whole number from 16 to 10000.";
            good = "500";
        }
        view.type(row, "eight or so");
        view.press_key(ImGuiKey_Enter);
        CHECK(view.settings().undoSteps == DEFAULT_UNDO_STEPS);
        CHECK(view.settings().undoSizeMib == DEFAULT_UNDO_SIZE_MIB);
        CHECK(view.panel.last_error() == problem);
        CHECK(view.label_holds(problem));
        view.type(row, good);
        view.press_key(ImGuiKey_Enter);
        CHECK(view.panel.last_error().empty());
        CHECK_FALSE(view.label_holds(problem));
        const bool isSteps = row == "undoSteps";
        CHECK(view.settings().undoSteps == (isSteps ? 500u : DEFAULT_UNDO_STEPS));
        CHECK(view.settings().undoSizeMib == (isSteps ? DEFAULT_UNDO_SIZE_MIB : 8192u));
    }

    TEST_CASE("preferences_panel - a change that did not fit is named under Size until the size allows it") {
        preferences_view view{};
        constexpr std::string_view NEEDED = "Size must be at least 5.241 GB.";
        view.panel.ask_for_undo_size(5366);
        view.draw();
        REQUIRE(view.has_row("undoSizeMib"));
        CHECK(view.label_holds(NEEDED));
        // Nothing is changed by itself.
        CHECK(view.settings().undoSizeMib == DEFAULT_UNDO_SIZE_MIB);
        view.type("undoSizeMib", "6");
        view.press_key(ImGuiKey_Enter);
        CHECK(view.settings().undoSizeMib == 6144);
        CHECK_FALSE(view.label_holds(NEEDED));
    }

    TEST_CASE("preferences_panel - a search finds rows on every page, by label, help, and name in the file") {
        preferences_view view{};
        const auto search = [&view](const char *text) {
            const std::string key = std::format("##{}", settings_window::SEARCH_KEY);
            const auto &field = CONJURE_REQUIRE_NOT_NULL(record().find(key));
            ImGui::ActivateItemByID(field.id);
            view.draw(2);
            ImGuiIO &io = ImGui::GetIO();
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_A, true);
            view.draw(1);
            io.AddKeyEvent(ImGuiKey_A, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            io.AddInputCharactersUTF8(text);
            view.draw(2);
        };
        search("LIGATURES");
        CHECK(view.pages() == std::vector<std::string>{std::string(preferences_panel::CODE_FONT_PAGE)});
        CHECK(view.has_row("codeLigatures"));
        search("undoSteps");
        CHECK(view.pages() == std::vector<std::string>{std::string(preferences_panel::UNDO_HISTORY_PAGE)});
        CHECK(view.has_row("undoSteps"));
        CHECK_FALSE(view.has_row("undoSizeMib"));
        // A page found by its title shows all of its rows.
        search("undo history");
        CHECK(view.has_row("undoSteps"));
        CHECK(view.has_row("undoSizeMib"));
        search("no such setting");
        CHECK(view.pages().empty());
        CHECK(record().find(settings_window::NO_MATCH_KEY) != nullptr);
    }

    TEST_CASE("preferences_panel - a settings file that can't be written leaves the choice for the session") {
        preferences_view view{};
        // A folder in the file's place.
        const std::filesystem::path file = view.editor.user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        std::filesystem::remove(file, error);
        REQUIRE(std::filesystem::create_directories(file, error));
        view.show(preferences_panel::CODE_FONT_PAGE);
        view.editor.log().clear();
        view.toggle("codeLigatures");
        CHECK_FALSE(view.settings().codeLigatures);
        CHECK(view.editor.log().contains(core::log_level::WARN, "the code ligatures setting could not be saved"));
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("preferences_panel - every page: zero canary and zero stock items at 100 and 150 % [kit_conformance]") {
        preferences_view view{};
        view.uiKit.kit().set_canary_enabled(true);
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            view.uiKit.kit().apply_theme(view.editor.context().themes().active(), scale);
            for (const std::string_view page : PAGES) {
                CAPTURE(page);
                view.show(page);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(view.uiKit.kit().canary_warnings() == 0);
            }
        }
    }
}
