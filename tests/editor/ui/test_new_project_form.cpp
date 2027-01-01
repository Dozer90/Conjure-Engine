#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"

#include "editor/core/commands/starting_objects.h"
#include "editor/kit/typography.h"
#include "editor/ui/new_project_form.h"
#include "editor/ui/project_flow.h"
#include "editor/ui/ui_common.h"

#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/user_settings.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor/ui/new_project_form.h (#469): the fields of a new project, which the start screen and File > New Project
// share: what they start with and what they answer.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using project_flow::project_template;

namespace {
    namespace ui_support = conjure::editor::ui::support;

    constexpr char SEPARATOR = static_cast<char>(std::filesystem::path::preferred_separator);

    [[nodiscard]] editor_test::headless_editor_options without_project() {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        return options;
    }

    /// <summary>
    /// The form in a window of its own, over an editor whose last new project went into 'games'.
    /// </summary>
    class shown_form final {
        public:
            testing::temp_directory games = {};
            editor_test::headless_editor editor{without_project()};
            kit_test::kit_test_frame frame{};
            new_project_form form = {};

        public:
            shown_form() {
                editor.context().user_settings().newProjectLocation = games.path();
                form.reset(editor.context());
                (void) draw();
            }

            /// <summary>
            /// One frame of the form; true when Enter ended the location's edit in it.
            /// </summary>
            bool draw() {
                bool submitted = false;
                frame.frame([this, &submitted] {
                    submitted = form.draw(kit::layout_cursor(), 510.0f, false);
                });
                return submitted;
            }

            [[nodiscard]] const kit::record_item &item(std::string_view key) {
                const kit::record_item *found = frame.kit().record().find(key);
                REQUIRE(found != nullptr);
                return *found;
            }

            [[nodiscard]] const kit::record_item &field(std::string_view key) {
                return item("##" + std::string(key));
            }

            [[nodiscard]] std::string text(const kit::record_item &shown) {
                return std::string(frame.kit().record().text_of(shown));
            }

            /// <summary>
            /// Starts the edit of a field and types over what it holds, without ending the edit.
            /// </summary>
            void type(std::string_view key, const std::string &value) {
                ImGui::ActivateItemByID(field(key).id);
                (void) draw();
                (void) draw();
                kit_test::type_text(value.c_str());
                (void) draw();
            }

            /// <summary>
            /// Presses and releases Enter, which ends an edit; true when the form took it as the person being done.
            /// </summary>
            bool enter() {
                kit_test::key(ImGuiKey_Enter, true);
                const bool submitted = draw();
                kit_test::key(ImGuiKey_Enter, false);
                (void) draw();
                return submitted;
            }

            // A complete example beside an ordinary pack. The service's labels die before the first draw.
            void install(bool present = true) {
                starter::catalogue catalogue = {};
                auto &items = catalogue.entries;
                items.push_back({.id = "scripts.other", .name = "Other", .pack = "Scripts"});
                std::vector<example_pack> examples = {};
                if (present) {
                    examples.push_back({
                      .id = "grid-sweeper", .name = "Grid Sweeper", .summary = "A drone puzzle in three flights",
                      .state = example_state::INSTALLED
                    });
                    items.push_back({.id = "grid-sweeper", .name = "Grid Sweeper",
                      .needs = {"grid.dishes", "grid.relay", "grid.cell"}});
                    items.push_back({.id = "grid.dishes", .name = "Dishes", .pack = "Grid Sweeper",
                      .subgroups = {"Pictures"}});
                    items.push_back({.id = "grid.relay", .name = "Relay", .pack = "Grid Sweeper",
                      .subgroups = {"Pictures"}});
                    items.push_back({.id = "grid.cell", .name = "Cell", .pack = "Grid Sweeper",
                      .needs = {"grid.relay"}, .subgroups = {"Prefabs"}});
                }
                form.set_catalogue(std::move(catalogue), examples);
                (void) draw();
                (void) draw();
            }

            [[nodiscard]] const kit::record_item &label(std::string_view name) {
                for (const auto &row : frame.kit().record().items()) {
                    if (text(row) == name) {
                        return row;
                    }
                }
                FAIL("Missing row " << name);
                return item("starter");
            }

            void click(u32 id) {
                ImGui::ActivateItemByID(id);
                (void) draw();
                (void) draw();
            }

            void click(std::string_view key) {
                click(item(key).id);
            }
    };
}

TEST_SUITE("editor/ui/new_project_form") {

    TEST_CASE("new_project_form - #469 starts with My Game where the last project went, and again after a reset") {
        shown_form shown;
        const project_template first = editor::support::NEEDS_SHAPES.empty() ? project_template::SIMPLE :
          project_template::EMPTY;
        const auto check_start = [&] {
            CHECK(shown.form.name() == "My Game");
            CHECK(ui_support::path_from_utf8(shown.form.location()) == shown.games.path());
            CHECK(shown.form.chosen_template() == first);
        };
        check_start();
        shown.type(new_project_form::NAME_KEY, "Other");
        CHECK_FALSE(shown.enter());
        shown.click(new_project_form::EMPTY_KEY);
        CHECK(shown.form.name() == "Other");
        CHECK(shown.form.chosen_template() == project_template::EMPTY);
        shown.form.reset(shown.editor.context());
        check_start();
    }

    TEST_CASE("new_project_form - #469 the name's folder follows the location while it is typed, no part of it") {
        shown_form shown;
        const std::string location = shown.form.location();
        CHECK(shown.form.own_folder() == std::format("{}My Game", SEPARATOR));
        shown.type(new_project_form::NAME_KEY, "Grid Sweeper");
        // Still being typed: the name and the folder follow, the location is what it was.
        CHECK(shown.form.name() == "Grid Sweeper");
        CHECK(shown.form.own_folder() == std::format("{}Grid Sweeper", SEPARATOR));
        CHECK(shown.form.location() == location);
        CHECK(shown.text(shown.field(new_project_form::LOCATION_KEY)) == location);
        // The location follows the name, so Enter in the name does not say the person is done.
        CHECK_FALSE(shown.enter());

        // White space around a name is no part of its folder, and there is none without a name or a location.
        shown.type(new_project_form::NAME_KEY, "  Spaced  ");
        CHECK(shown.form.own_folder() == std::format("{}Spaced", SEPARATOR));
        (void) shown.enter();
        shown.type(new_project_form::NAME_KEY, "   ");
        CHECK(shown.form.own_folder().empty());
        (void) shown.enter();
        shown.type(new_project_form::NAME_KEY, "Back");
        (void) shown.enter();
        shown.type(new_project_form::LOCATION_KEY, " ");
        CHECK(shown.enter());
        CHECK(shown.form.location().empty());
        CHECK(shown.form.own_folder().empty());
    }

    TEST_CASE("new_project_form - #469 a pasted location loses its quotes and stands as the system writes it") {
        shown_form shown;
        const std::string pasted = std::format("  \"{}/\" ", shown.games.path().generic_string());
        shown.type(new_project_form::LOCATION_KEY, pasted);
        CHECK(shown.enter());
        const std::string location = shown.form.location();
        CHECK(location == ui_support::native_path_text(shown.games.path()) + SEPARATOR);
        // It ends with a separator already, so the folder after it starts without one.
        CHECK(shown.form.own_folder() == "My Game");
    }

    TEST_CASE("new_project_form - #469 a click on a template's row chooses it, one this build cannot make says why") {
        shown_form shown;
        shown.click(new_project_form::EMPTY_KEY);
        CHECK(shown.form.chosen_template() == project_template::EMPTY);
        CHECK(shown.item(new_project_form::EMPTY_KEY).fill == kit::colour_token::ACCENT_SOFT);
        shown.click(new_project_form::SIMPLE_KEY);
        const kit::record_item &simple = shown.item(new_project_form::SIMPLE_KEY);
        if (editor::support::NEEDS_SHAPES.empty()) {
            CHECK(shown.form.chosen_template() == project_template::SIMPLE);
            CHECK(simple.fill == kit::colour_token::ACCENT_SOFT);
            CHECK(shown.item(new_project_form::EMPTY_KEY).fill != kit::colour_token::ACCENT_SOFT);
        } else {
            CHECK(shown.form.chosen_template() == project_template::EMPTY);
            CHECK(simple.has(kit::item_state_flags::DISABLED));
            CHECK(shown.text(simple).find(editor::support::NEEDS_SHAPES) != std::string::npos);
        }
    }

    TEST_CASE("new_project_form - #470 the location ends in the project's own folder, and no line repeats the path") {
        // The bundled fonts: fixed metrics give a text its size but draw no letters. Found with an editor of its own,
        // so before the form's.
        const std::array<std::filesystem::path, 1> fonts = {editor_test::bundled_font_folder()};
        shown_form shown;
        CONJURE_REQUIRE_OK(shown.frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, fonts));
        const auto faint_ink = [&shown] {
            const kit::rect area = shown.field(new_project_form::LOCATION_KEY).bounds;
            const ImGuiWindow *window = shown.frame.frame([&shown] {
                (void) shown.form.draw(kit::layout_cursor(), 510.0f, false);
            });
            const theme_colour faint = shown.frame.kit().tokens().colour(kit::colour_token::FAINT);
            // Other parts of the page use the faint colour too, so only what lies in the field counts.
            return editor_test::drawn_in(window, faint, area).width();
        };
        // Short enough to leave the folder room in the field, which the path of a temporary folder may not be.
        shown.type(new_project_form::LOCATION_KEY, (shown.games.path().root_path() / "Games").string());
        (void) shown.enter();
        CHECK(faint_ink() > 0.0f);
        std::vector<std::string> labels = {};
        for (const kit::record_item &item : shown.frame.kit().record().items()) {
            const std::string text = shown.text(item);
            CHECK(text.find(".cnjr") == std::string::npos);
            // A field's label stands at its left, in the field's own row.
            for (const auto &[name, key] : {
              std::pair("Project name", new_project_form::NAME_KEY),
              std::pair("Location", new_project_form::LOCATION_KEY)
            }) {
                if (text == name) {
                    const kit::rect &field = shown.field(key).bounds;
                    CHECK(item.bounds.max.x < field.min.x);
                    CHECK(item.bounds.centre().y == doctest::Approx(field.centre().y));
                    labels.push_back(text);
                }
            }
        }
        CHECK(labels == std::vector<std::string>{"Project name", "Location"});
        shown.type(new_project_form::NAME_KEY, " ");
        (void) shown.enter();
        CHECK(faint_ink() == 0.0f);
    }

    TEST_CASE("new_project_form - #541 an example locks its tree and switching back restores individual ticks") {
        shown_form shown;
        shown.install();
        shown.click(new_project_form::EMPTY_KEY);
        shown.click("template_grid-sweeper");
        REQUIRE(shown.form.template_id() == "grid-sweeper");
        CHECK(shown.text(shown.item("template_grid-sweeper")) == "Grid Sweeper A drone puzzle in three flights");
        CHECK(shown.item("template_grid-sweeper").bounds.min.y > shown.item("template_first_person").bounds.min.y);
        CHECK(shown.item("template_grid-sweeper").bounds.max.y <= shown.item("templates").bounds.max.y);
        CHECK(shown.item("grid.dishes").bounds.min.x > shown.label("Pictures").bounds.min.x);
        CHECK(shown.label("Pictures").bounds.min.x > shown.label("Grid Sweeper").bounds.min.x);
        CHECK(shown.label("all 3").bounds.min.x > shown.label("Grid Sweeper").bounds.max.x - 1.0f);
        for (const auto *key : {"grid.dishes", "grid.relay", "grid.cell"}) {
            CHECK(shown.item(key).has(kit::item_state_flags::DISABLED));
            CHECK(shown.item(key).fill == kit::colour_token::CONTROL);
        }
        CHECK(shown.label("Pictures").has(kit::item_state_flags::DISABLED));
        CHECK(shown.form.starter_items().empty());
        shown.click(new_project_form::EMPTY_KEY);
        shown.click("grid.dishes");
        CHECK(shown.form.starter_items() == std::vector<std::string>{"grid.dishes"});
        CHECK(shown.label("1 of 3").bounds.min.y < shown.label("1 of 2").bounds.min.y);
        CHECK_FALSE(shown.label("Pictures").has(kit::item_state_flags::DISABLED));
        shown.click("template_grid-sweeper");
        shown.click("grid.relay");
        shown.click(new_project_form::EMPTY_KEY);
        CHECK(shown.form.starter_items() == std::vector<std::string>{"grid.dishes"});
        CHECK(shown.item("grid.relay").fill == kit::colour_token::SUNKEN);
        shown.click("grid.cell");
        CHECK(shown.item("grid.relay").has(kit::item_state_flags::DISABLED));
        CHECK(shown.item("grid.relay").fill == kit::colour_token::CONTROL);
        shown.click("grid.cell");
        CHECK_FALSE(shown.item("grid.relay").has(kit::item_state_flags::DISABLED));
        shown.click(shown.label("Pictures").id);
        CHECK(shown.form.starter_items() == std::vector<std::string>{"grid.dishes", "grid.relay"});
        shown.click(shown.label("Grid Sweeper").id);
        CHECK(shown.form.starter_items().size() == 3);
        shown.click(shown.label("Grid Sweeper").id);
        CHECK(shown.form.starter_items().empty());
    }

    TEST_CASE("new_project_form - #541 losing the example removes its ticks but keeps unrelated choices and fields") {
        shown_form shown;
        shown.install();
        shown.click("scripts.other");
        shown.click("template_grid-sweeper");
        shown.click(new_project_form::EMPTY_KEY);
        shown.click("grid.dishes");
        shown.click("template_grid-sweeper");
        REQUIRE(shown.form.starter_items().size() == 2);
        shown.type(new_project_form::NAME_KEY, "Keep This Name");
        (void) shown.enter();
        const auto location = shown.form.location();
        shown.install(false);
        (void) shown.draw();
        CHECK(shown.form.template_id() == project_flow::template_id(project_template::SIMPLE));
        CHECK(shown.form.starter_items() == std::vector<std::string>{"scripts.other"});
        CHECK(shown.form.name() == "Keep This Name");
        CHECK(shown.form.location() == location);
        CHECK(shown.frame.kit().record().find("template_grid-sweeper") == nullptr);
        CHECK(shown.frame.kit().record().find("grid.dishes") == nullptr);
        const auto message = editor::support::NEEDS_SHAPES.empty() ? "Example removed. Switched to Simple." :
          "Example removed. Switched to Empty.";
        CHECK(shown.label(message).bounds.min.y > shown.item("##folder").bounds.max.y);
    }

    TEST_CASE("new_project_form - #541 the selected example and its requirements allocate nothing at rest") {
        shown_form shown;
        shown.install();
        shown.form.select_example("grid-sweeper");
        for (usize i = 0; i < 5; ++i) {
            (void) shown.draw();
        }
        REQUIRE(shown.item("grid.cell").has(kit::item_state_flags::DISABLED));
        CONJURE_CHECK_NO_ALLOCATIONS((void) shown.draw());
    }

    TEST_CASE("new_project_form - #541 a tall pack reveals the template and group and scrolls independently") {
        for (const f32 scale : {1.0f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            shown_form shown;
            shown.frame.scope().set_display_size(math::vec2(1280.0f, 900.0f));
            shown.frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            starter::catalogue catalogue = {};
            for (usize i = 0; i < 10; ++i) {
                catalogue.entries.push_back({.id = std::format("item{}", i), .name = "Script", .pack = "Scripts"});
            }
            starter::item game = {.id = "grid-sweeper", .name = "Grid Sweeper"};
            for (usize i = 0; i < 20; ++i) {
                const auto id = std::format("grid.item{}", i);
                game.needs.push_back(id);
                catalogue.entries.push_back({
                  .id = id, .name = "Sample", .pack = game.name, .subgroups = {i < 2 ? "Pictures" : "Scripts"}
                });
            }
            catalogue.entries.push_back(std::move(game));
            const std::array entries = {example_pack{
              .id = "grid-sweeper", .name = "Grid Sweeper", .state = example_state::INSTALLED
            }};
            shown.form.set_catalogue(std::move(catalogue), entries);
            const auto draw = [&] {
                shown.frame.frame([&] {
                    (void) shown.form.draw(kit::layout_cursor(), 510.0f * scale, false);
                });
            };
            draw();
            draw();
            shown.form.select_example("grid-sweeper");
            draw();
            draw();
            const auto templates = shown.item("templates").bounds;
            const auto content = shown.item("starter").bounds;
            const auto last = shown.item("template_grid-sweeper").bounds;
            CHECK(last.max.y <= templates.max.y);
            CHECK(last.min.y > templates.min.y);
            CHECK(content.contains(shown.label("all 20").bounds.centre()));
            const auto point = shown.item("grid.item0").bounds.centre();
            REQUIRE(content.contains(point));
            shown.frame.set_mouse(point, false);
            for (usize i = 0; i < 80; ++i) {
                draw();
            }
            CHECK(shown.label("Needed by Grid Sweeper").kind == kit::widget_kind::LABEL);
            CHECK(shown.frame.kit().record().find("grid.item19") == nullptr);
            for (usize notch = 0; notch < 20; ++notch) {
                ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
                draw();
            }
            CHECK(content.contains(shown.item("grid.item19").bounds.centre()));
            CHECK(shown.item("template_grid-sweeper").bounds.min.y == last.min.y);
            shown.frame.set_mouse(templates.centre(), false);
            draw();
            draw();
            ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
            draw();
            draw();
            CHECK(shown.item("template_grid-sweeper").bounds.min.y > last.min.y);
            CHECK(content.contains(shown.item("grid.item19").bounds.centre()));
        }
    }
}
