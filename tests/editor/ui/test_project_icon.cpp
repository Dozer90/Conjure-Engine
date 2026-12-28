#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"

#include "editor/ui/project_icon.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"

#include <filesystem>

// editor/ui/project_icon.h (#469): the icon of a project, which is Conjure's own until a project can choose one.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    [[nodiscard]] editor_test::headless_editor_options without_project() {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        return options;
    }
}

TEST_SUITE("editor/ui/project_icon") {

    TEST_CASE("draw_project_icon - #469 every project shows Conjure's icon in the accent, inside its tile") {
        kit_test::kit_test_frame frame;
        editor_test::headless_editor editor(without_project());
        const editor_context &context = editor.context();
        const kit::rect tile = kit::rect::at(math::vec2(40.0f, 60.0f), math::vec2(68.0f, 68.0f));
        const kit::token_set &tokens = frame.kit().tokens();
        for (const char *path : {"", "/games/one/one.cnjr", "/games/two/two.cnjr"}) {
            CAPTURE(path);
            const ImGuiWindow *window = frame.frame([&] {
                draw_project_icon(kit::painter::window(), tile, context, std::filesystem::path(path));
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            const kit::rect mark = kit_test::vertex_bounds(drawList, tokens.colour(kit::colour_token::ACCENT));
            CHECK(mark.width() > 24.0f);
            CHECK(mark.height() > 40.0f);
            CHECK(tile.min.x <= mark.min.x);
            CHECK(tile.min.y <= mark.min.y);
            CHECK(mark.max.x <= tile.max.x);
            CHECK(mark.max.y <= tile.max.y);
        }
    }

    TEST_CASE("draw_project_icon - #469 dimmed, nothing of it is in the accent") {
        kit_test::kit_test_frame frame;
        editor_test::headless_editor editor(without_project());
        const editor_context &context = editor.context();
        const kit::rect tile = kit::rect::at(math::vec2(40.0f, 60.0f), math::vec2(68.0f, 68.0f));
        const ImGuiWindow *window = frame.frame([&] {
            draw_project_icon(kit::painter::window(), tile, context, {}, true);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const kit::token_set &tokens = frame.kit().tokens();
        CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::ACCENT)) == 0);
        CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::DISABLED_TEXT)) > 0);
        // A tile without a size draws nothing.
        const ImGuiWindow *empty = frame.frame([&] {
            draw_project_icon(kit::painter::window(), kit::rect{}, context, {});
        });
        const ImDrawList &nothing = kit_test::window_draw_list(empty);
        CHECK(kit_test::count_vertices(nothing, tokens.colour(kit::colour_token::ACCENT)) == 0);
    }
}
