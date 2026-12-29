#pragma once

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/editor/editor_context.h"
#include "conjure/engine/engine_context.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>

// A game UI for the editor's Play tests: a screen whose root panel paints its whole surface one colour, and a
// registry that creates it at the start of the game as "Hud". HUD_PROJECT_JSON is the project.json member that names
// the registry (headless_editor_options::extraProjectJson); add_hud writes both files into the project and imports
// them, so play.start finds them, and show_hud presents the instance play.start created.

namespace editor_test {

    inline constexpr std::string_view HUD_INSTANCE = "Hud";

    inline constexpr std::string_view HUD_PROJECT_JSON = R"("ui": {"registry": "assets://ui/game.uiregistry.json"})";

    inline constexpr std::string_view HUD_DOCUMENT = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 2, "nextMemberId": 1,
      "contract": {"name": "TestHud", "properties": [], "events": []},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [1, 0, 0, 1], "children": []},
      "bindings": [], "routes": []})";

    inline constexpr std::string_view HUD_REGISTRY = R"({"format": "conjure.ui_registry", "version": 1,
      "instances": [{"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}]})";

    /// <summary>
    /// Writes the HUD and its registry under the project's assets/ui and imports them (the document first, which the
    /// registry names).
    /// </summary>
    inline void add_hud(headless_editor &editor, std::string_view document = HUD_DOCUMENT) {
        const std::filesystem::path folder = editor.project_directory() / "assets" / "ui";
        std::filesystem::create_directories(folder);
        const auto write = [&folder](std::string_view name, std::string_view text) {
            std::ofstream output(folder / name, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << text;
        };
        write("hud.ui.json", document);
        write("game.uiregistry.json", HUD_REGISTRY);
        for (const std::string_view source : {"assets://ui/hud.ui.json", "assets://ui/game.uiregistry.json"}) {
            (void) editor.ok("asset.import", conjure::core::json::object({{"source", source}}));
        }
    }

    /// <summary>
    /// Presents the HUD the game UI created at play.start: a screen created at startup is not shown until asked.
    /// </summary>
    inline void show_hud(headless_editor &editor) {
        conjure::ui::ui_runtime *runtime = editor.context().engine_context().ui;
        REQUIRE(runtime != nullptr);
        const conjure::ui::instance_handle hud = runtime->find_registered(conjure::ui::GAME_CONTEXT, HUD_INSTANCE);
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(runtime->show_screen(hud));
    }
}
