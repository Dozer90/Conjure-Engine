#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/picture_test_support.h"

#include "editor/ui/project_icon.h"

#include "conjure/core/image.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor/ui/project_icon.h (#469, #492): the icon of a project on the start screen, its own picture or Conjure's, and
// the job that reads that picture for a project nobody opened. project_icon, the open project's in Project Settings, is
// tested in test_asset_pictures.cpp.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    [[nodiscard]] editor_test::headless_editor_options without_project() {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        return options;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    constexpr u32 SIDE = 68;

    /// <summary>
    /// Writes the project 'name' into its own folder of 'folders', with 'icon' as its icon; its file, UTF-8.
    /// </summary>
    [[nodiscard]] std::string write_project(
      const testing::temp_directory &folders,
      std::string_view name,
      std::string_view icon,
      std::string_view assetsRoot = "assets"
    ) {
        const std::string file = std::format("{}/{}.cnjr", name, name);
        CONJURE_REQUIRE_OK(folders.write_text(
          file,
          std::format(
            R"({{"schema_version": 1, "name": "{}", "assets_root": "{}", "icon": "{}"}})", name, assetsRoot, icon
          )
        ));
        return folders.file(file).generic_string();
    }

    /// <summary>
    /// Writes a square picture of one colour to 'path' of 'folders'.
    /// </summary>
    void write_picture(const testing::temp_directory &folders, std::string_view path, const core::rgba8 &colour) {
        const std::filesystem::path file = folders.file(path);
        std::filesystem::create_directories(file.parent_path());
        core::image picture(256, 256);
        picture.fill(colour);
        CONJURE_REQUIRE_OK(picture.save_png(file));
    }

    /// <summary>
    /// What a frame that draws 'file' alone shows for it.
    /// </summary>
    [[nodiscard]] u64 show_alone(editor_test::picture_editor &editor, recent_icons &icons, std::string_view file) {
        icons.begin(editor.context());
        return icons.show(editor.context(), file, SIDE);
    }

    /// <summary>
    /// Frames that show 'files' in this order until the last one has its picture; what each shows then. One project is
    /// read after the other, so all of them were read by then.
    /// </summary>
    [[nodiscard]] std::vector<u64> wait_for_last(
      editor_test::picture_editor &editor,
      recent_icons &icons,
      const std::vector<std::string> &files
    ) {
        std::vector<u64> shown = {};
        REQUIRE(editor_test::step_until([&] {
            shown.clear();
            icons.begin(editor.context());
            for (const std::string &file : files) {
                shown.push_back(icons.show(editor.context(), file, SIDE));
            }
            editor.end_frame();
        }, [&] {
            return !shown.empty() && shown.back() != 0;
        }));
        return shown;
    }
#endif
}

TEST_SUITE("editor/ui/project_icon") {

    TEST_CASE("draw_project_icon - #469 a project without a picture shows Conjure's icon in the accent, in its tile") {
        kit_test::kit_test_frame frame;
        editor_test::headless_editor editor(without_project());
        recent_icons icons = {};
        const kit::rect tile = kit::rect::at(math::vec2(40.0f, 60.0f), math::vec2(68.0f, 68.0f));
        const kit::token_set &tokens = frame.kit().tokens();
        for (const char *path : {"", "/games/one/one.cnjr", "/games/two/two.cnjr"}) {
            CAPTURE(path);
            const ImGuiWindow *window = frame.frame([&] {
                icons.begin(editor.context());
                draw_project_icon(kit::painter::window(), tile, icons.show(editor.context(), path, 68));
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
        const kit::rect tile = kit::rect::at(math::vec2(40.0f, 60.0f), math::vec2(68.0f, 68.0f));
        const ImGuiWindow *window = frame.frame([&] {
            draw_project_icon(kit::painter::window(), tile, 0, true);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const kit::token_set &tokens = frame.kit().tokens();
        CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::ACCENT)) == 0);
        CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::DISABLED_TEXT)) > 0);
        // A tile without a size draws nothing.
        const ImGuiWindow *empty = frame.frame([&] {
            draw_project_icon(kit::painter::window(), kit::rect{});
        });
        const ImDrawList &nothing = kit_test::window_draw_list(empty);
        CHECK(kit_test::count_vertices(nothing, tokens.colour(kit::colour_token::ACCENT)) == 0);
    }

    TEST_CASE("draw_project_icon - #492 a project's own picture covers the tile in place of Conjure's icon") {
        kit_test::kit_test_frame frame;
        constexpr u64 PICTURE = 0xC0FFEEu;
        const kit::rect tile = kit::rect::at(math::vec2(40.0f, 60.0f), math::vec2(68.0f, 68.0f));
        const kit::token_set &tokens = frame.kit().tokens();
        for (const bool dimmed : {false, true}) {
            CAPTURE(dimmed);
            const ImGuiWindow *window = frame.frame([&] {
                draw_project_icon(kit::painter::window(), tile, PICTURE, dimmed);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            usize pictures = 0;
            for (const ImDrawCmd &command : drawList.CmdBuffer) {
                if (command.ElemCount == 0 || static_cast<u64>(command.GetTexID()) != PICTURE) {
                    continue;
                }
                ++pictures;
                kit::rect covered = {math::vec2(1000.0f), math::vec2(-1000.0f)};
                for (u32 offset = 0; offset < command.ElemCount; ++offset) {
                    const ImDrawIdx index = drawList.IdxBuffer[static_cast<int>(command.IdxOffset + offset)];
                    const ImDrawVert &vertex = drawList.VtxBuffer[static_cast<int>(command.VtxOffset + index)];
                    covered.min.x = std::min(covered.min.x, vertex.pos.x);
                    covered.min.y = std::min(covered.min.y, vertex.pos.y);
                    covered.max.x = std::max(covered.max.x, vertex.pos.x);
                    covered.max.y = std::max(covered.max.y, vertex.pos.y);
                }
                // To the pixel: the edge of a rounded picture is smoothed.
                CHECK(std::abs(covered.min.x - tile.min.x) <= 1.0f);
                CHECK(std::abs(covered.min.y - tile.min.y) <= 1.0f);
                CHECK(std::abs(covered.max.x - tile.max.x) <= 1.0f);
                CHECK(std::abs(covered.max.y - tile.max.y) <= 1.0f);
            }
            CHECK(pictures == 1);
            CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::ACCENT)) == 0);
            // Conjure's icon is in the disabled text only while dimmed. Midnight's faint is the same colour, and the
            // edge of a tile that is not dimmed has it.
            if (dimmed) {
                CHECK(kit_test::count_vertices(drawList, tokens.colour(kit::colour_token::DISABLED_TEXT)) == 0);
            }
            // Under half of the panel's colour, as a disabled asset field shows its picture.
            theme_colour veil = tokens.colour(kit::colour_token::PANEL);
            veil.a = 127;
            CHECK((kit_test::count_vertices(drawList, veil) > 0) == dimmed);
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("recent_icons - #492 a project that is not open shows its own picture once a job has read it") {
        testing::temp_directory folders = {};
        write_picture(folders, "one/assets/art/logo.png", core::rgba8{10, 200, 30, 255});
        const std::string file = write_project(folders, "one", "assets://art/logo.png");
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        const u32 before = editor.window_renderer().imgui()->texture_count();
        recent_icons icons = {};
        // No frame waits for the disk.
        CHECK(show_alone(editor, icons, file) == 0);
        const u64 picture = wait_for_last(editor, icons, {file})[0];
        CHECK(show_alone(editor, icons, file) == picture);
        CHECK(editor.window_renderer().imgui()->texture_count() == before + 1);
        // The project was only read: nothing was imported or written into its folder.
        CHECK_FALSE(std::filesystem::exists(folders.file("one/.conjure")));
        CHECK_FALSE(std::filesystem::exists(folders.file("one/assets/art/logo.png.meta")));
        // The engine's own renderer has no ImGui renderer to draw with.
        editor.use_window_renderer(false);
        CHECK(show_alone(editor, icons, file) == 0);
    }

    TEST_CASE("recent_icons - #492 a picture that is missing, broken, or not the project's own leaves Conjure's icon") {
        testing::temp_directory folders = {};
        const core::rgba8 green = {10, 200, 30, 255};
        write_picture(folders, "elsewhere/logo.png", green);
        write_picture(folders, "clear/assets/logo.png", core::rgba8{10, 200, 30, 0});
        write_picture(folders, "engines/assets/logo.png", green);
        write_picture(folders, "good/assets/logo.png", green);
        CONJURE_REQUIRE_OK(folders.write_text("broken/assets/logo.png", "no picture"));
        CONJURE_REQUIRE_OK(folders.write_text("damaged/damaged.cnjr", "{"));
        const std::string linked = write_project(folders, "linked", "assets://art/logo.png");
        std::filesystem::create_directories(folders.file("linked/assets"));
        const std::string refused = testing::link_folder(folders.file("elsewhere"), folders.file("linked/assets/art"));
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);
        const std::vector<std::string> files = {
            "",
            write_project(folders, "none", ""),
            write_project(folders, "gone", "assets://logo.png"),
            write_project(folders, "broken", "assets://logo.png"),
            write_project(folders, "clear", "assets://logo.png"),
            write_project(folders, "engines", "engine://logo.png"),
            write_project(folders, "outside", "assets://logo.png", "../elsewhere"),
            linked,
            folders.file("damaged/damaged.cnjr").generic_string(),
            folders.file("never/never.cnjr").generic_string(),
            write_project(folders, "good", "assets://logo.png"),
        };
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        recent_icons icons = {};
        const std::vector<u64> shown = wait_for_last(editor, icons, files);
        REQUIRE(shown.size() == files.size());
        for (usize index = 0; index + 1 < files.size(); ++index) {
            CAPTURE(files[index]);
            CHECK(shown[index] == 0);
        }
    }

    TEST_CASE("recent_icons - #492 asked again, a project that went back to Conjure's icon gives its picture back") {
        testing::temp_directory folders = {};
        write_picture(folders, "one/assets/logo.png", core::rgba8{10, 200, 30, 255});
        const std::string file = write_project(folders, "one", "assets://logo.png");
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        const u32 before = editor.window_renderer().imgui()->texture_count();
        recent_icons icons = {};
        const u64 picture = wait_for_last(editor, icons, {file})[0];
        CHECK(write_project(folders, "one", "") == file);
        // The disk is read when it is asked for again, never by itself. The picture stays until the answer is there.
        CHECK(show_alone(editor, icons, file) == picture);
        icons.ask_again();
        CHECK(show_alone(editor, icons, file) == picture);
        u64 shown = picture;
        REQUIRE(editor_test::step_until([&] {
            shown = show_alone(editor, icons, file);
            editor.end_frame();
        }, [&] {
            return shown == 0;
        }));
        CHECK(editor.window_renderer().imgui()->texture_count() == before);
    }

    TEST_CASE("recent_icons - #492 a picture a row has drawn stays for that frame, though a job finds it gone") {
        testing::temp_directory folders = {};
        write_picture(folders, "one/assets/logo.png", core::rgba8{10, 200, 30, 255});
        const std::string file = write_project(folders, "one", "assets://logo.png");
        const std::string next = write_project(folders, "two", "");
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        recent_icons icons = {};
        const u64 picture = wait_for_last(editor, icons, {next, file})[1];
        const u32 registered = editor.window_renderer().imgui()->texture_count();
        CHECK(write_project(folders, "one", "") == file);
        icons.ask_again();
        CHECK(show_alone(editor, icons, file) == picture);
        // The job ends between two rows of one frame. Not waited for on this thread: the main one reads no disk.
        core::jobs::dedicated_thread waiting("icon-read", [&editor](std::stop_token) {
            editor.context().engine_context().jobs->wait_idle();
        });
        waiting.join();
        // The first row's id is in the draw list by now, and the renderer draws the font atlas for one it lacks.
        CHECK(icons.show(editor.context(), next, SIDE) == 0);
        CHECK(editor.window_renderer().imgui()->texture_count() == registered);
        CHECK(icons.show(editor.context(), file, SIDE) == picture);
        editor.end_frame();
        CHECK(show_alone(editor, icons, file) == 0);
        CHECK(editor.window_renderer().imgui()->texture_count() == registered - 1);
    }

    TEST_CASE("recent_icons - #492 a read the full queue runs in a frame leaves the disk alone, and a worker does it") {
        testing::temp_directory folders = {};
        write_picture(folders, "one/assets/logo.png", core::rgba8{10, 200, 30, 255});
        const std::string file = write_project(folders, "one", "assets://logo.png");
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        recent_icons icons = {};
        // The job system's inline fallback also runs when its queue is full.
        core::jobs::job_system inlineJobs = {};
        auto *workers = std::exchange(editor.context().engine_context().jobs, &inlineJobs);
        for (int frame = 0; frame < 3; ++frame) {
            CHECK(show_alone(editor, icons, file) == 0);
        }
        editor.context().engine_context().jobs = workers;
        CHECK(wait_for_last(editor, icons, {file})[0] != 0);
    }
#endif
}
