#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "ui/draw_test_support.h"
#include "ui/picture_test_support.h"

#include "conjure/core/types.h"
#include "editor/ui/asset_pictures.h"
#include "editor/ui/project_icon.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_database.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/core/image.h"
    #include "conjure/core/jobs/job_system.h"
    #include "conjure/core/json/document.h"
    #include "conjure/editor/ui/editor_workspace.h"
    #include "conjure/editor/ui/imgui_frame_scope.h"
    #include "conjure/editor/ui/panels/asset_browser_panel.h"
    #include "conjure/editor/ui/panels/asset_properties_panel.h"
    #include "conjure/editor/user_settings.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "editor/ui/panels/picture_tab.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <semaphore>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor/ui/asset_pictures.h (#183): the pictures on the Assets panel's tiles. Read small by a job for what is on
// screen alone, uploaded under an id of their own, read again after a reimport, held to a limit of memory, and given
// back; and editor/ui/project_icon.h, the picture of the project's icon. Everything runs on the null device, in a
// project on the disk, through a renderer with an ImGui renderer.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    /// <summary>
    /// A project on the disk, open in an editor whose renderer is the window's.
    /// </summary>
    class picture_project {
        private:
            testing::temp_directory mDirectory = {};
            std::optional<editor_test::picture_editor> mEditor = std::nullopt;

        public:
            picture_project() {
                editor_test::write_project(mDirectory.path(), "pictures", "");
                mEditor.emplace(mDirectory.path());
                mEditor->use_window_renderer(true);
            }

        public:
            [[nodiscard]] editor_test::picture_editor &editor() noexcept {
                return *mEditor;
            }

            [[nodiscard]] editor_context &context() noexcept {
                return mEditor->context();
            }

            [[nodiscard]] renderer::renderer &renderer() noexcept {
                return mEditor->window_renderer();
            }

            [[nodiscard]] const std::filesystem::path &directory() const noexcept {
                return mDirectory.path();
            }

            /// <summary>
            /// Writes a square picture of one colour to assets/'name' and imports it, again when it is there already.
            /// </summary>
            void import(std::string_view name, u32 side, const core::rgba8 &colour) {
                core::image picture(side, side);
                picture.fill(colour);
                CONJURE_REQUIRE_OK(picture.save_png(mDirectory.path() / "assets" / std::filesystem::path(name)));
                (void) mEditor->ok("asset.import", core::json::object({{"source", name}}));
            }

            [[nodiscard]] assets::asset_record record(std::string_view name) {
                for (const assets::asset_record &entry : context().asset_database()->records()) {
                    if (entry.relativePath == name) {
                        return entry;
                    }
                }
                FAIL("no asset named " << name);
                return {};
            }
    };

    // A 536 px canvas with 512 px left after the Fit margins. Only the tab schedules on the test pool.
    struct picture_window {
        picture_project project = {};
        imgui_frame_scope scope{math::vec2(900, 600)};
        editor_test::ui_kit uiKit;
        picture_tab tab = {};
        picture_uploads budget = {};
        core::jobs::job_system jobs = {};

        explicit picture_window() {
            CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1, .maxQueuedJobs = 1}));
        }

        ~picture_window() {
            tab.clear(project.context());
        }

        void frame(const assets::asset_record &file) {
            auto &context = project.context();
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(900, 600));
                ImGui::Begin("Picture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
                auto *workers = std::exchange(context.engine_context().jobs, &jobs);
                (void) tab.draw(context, {{12, 12}, {838, 580}}, file, 1, budget);
                context.engine_context().jobs = workers;
                ImGui::End();
            }
            scope.end_frame();
            project.editor().end_frame();
        }
    };

    // Check the actual clipped image quads, including the strips revealed by a zoom out. Counting
    // only the painted area could let an overlap over the same translucent pixel hide a gap.
    usize picture_quads(const kit::rect &expected) {
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName("Picture"));
        const auto &draw = *window.DrawList;
        std::vector<kit::rect> pieces = {};
        f32 area = 0;
        for (const ImDrawCmd &command : draw.CmdBuffer) {
            if (command.ElemCount == 0 || command.GetTexID() == ImGui::GetIO().Fonts->TexID) {
                continue;
            }
            const auto clip = command.ClipRect;
            if (clip.w <= expected.min.y) {
                continue;
            }
            REQUIRE(command.ElemCount % 6 == 0);
            for (u32 start = 0; start < command.ElemCount; start += 6) {
                math::vec2 low(1.0e9f);
                math::vec2 high(-1.0e9f);
                for (u32 i = 0; i < 6; ++i) {
                    const auto index = draw.IdxBuffer[static_cast<int>(command.IdxOffset + start + i)];
                    const auto point = draw.VtxBuffer[static_cast<int>(command.VtxOffset + index)].pos;
                    low = glm::min(low, math::vec2(point.x, point.y));
                    high = glm::max(high, math::vec2(point.x, point.y));
                }
                const kit::rect part = {glm::max(low, math::vec2(clip.x, clip.y)),
                  glm::min(high, math::vec2(clip.z, clip.w))};
                if (part.empty()) {
                    continue;
                }
                CHECK(glm::max(part.min, expected.min) == part.min);
                CHECK(glm::min(part.max, expected.max) == part.max);
                for (const auto &other : pieces) {
                    const kit::rect overlap = {glm::max(part.min, other.min), glm::min(part.max, other.max)};
                    CHECK(overlap.empty());
                }
                pieces.push_back(part);
                area += part.width() * part.height();
            }
        }
        if (!pieces.empty()) {
            CHECK(area == expected.width() * expected.height());
        }
        return pieces.size();
    }

    /// <summary>
    /// One frame of tiles for 'shown', pictures of 'side' pixels: what each shows.
    /// </summary>
    std::vector<u64> tiles_frame(
      picture_project &project,
      asset_pictures &pictures,
      const std::vector<assets::asset_record> &shown,
      u32 side
    ) {
        std::vector<u64> textures = {};
        pictures.begin(project.context(), side);
        for (const assets::asset_record &record : shown) {
            textures.push_back(pictures.show(project.context(), record.id, record.payloadHash));
        }
        pictures.end(project.context());
        CHECK(pictures.reading() <= asset_pictures::MAX_READS);
        CHECK(pictures.bytes() <= asset_pictures::MAX_BYTES);
        project.editor().end_frame();
        return textures;
    }

    /// <summary>
    /// Frames until each of 'shown' has its picture; what they show then.
    /// </summary>
    std::vector<u64> wait_for_pictures(
      picture_project &project,
      asset_pictures &pictures,
      const std::vector<assets::asset_record> &shown,
      u32 side
    ) {
        std::vector<u64> textures = {};
        REQUIRE(editor_test::step_until([&] {
            textures = tiles_frame(project, pictures, shown, side);
        }, [&] {
            return !textures.empty() && std::find(textures.begin(), textures.end(), u64{0}) == textures.end();
        }));
        return textures;
    }
}

TEST_SUITE("editor/ui/asset_pictures") {

    TEST_CASE("picture_tab - a full queue defers the read to a worker on a later frame") {
        picture_window window;
        window.project.import("map.png", 128, core::rgba8{10, 20, 30, 255});
        const auto file = window.project.record("map.png");
        auto &backend = *window.project.renderer().imgui();
        const u32 before = backend.texture_count();
        std::binary_semaphore entered(0);
        std::binary_semaphore release(0);
        auto &jobs = window.jobs;
        (void) jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        (void) jobs.schedule([] {});
        window.frame(file);
        release.release();
        jobs.wait_idle();
        CHECK(jobs.stats().queueFullFallbacks == 1);
        CHECK(jobs.stats().scheduled == 3);
        CHECK(backend.texture_count() == before);
        REQUIRE(editor_test::step_until([&] { window.frame(file); }, [&] {
            return backend.texture_count() > before;
        }));
        // The worker had to read both the header and the pixels after the fallback.
        CHECK(jobs.stats().scheduled == 5);
        CHECK(jobs.stats().inlineExecutions == 1);
    }

    TEST_CASE("picture_tab - no workers gives one stable reason without scheduling a read") {
        picture_window window;
        window.project.import("map.png", 128, core::rgba8{10, 20, 30, 255});
        const auto file = window.project.record("map.png");
        window.jobs.stop();
        CONJURE_REQUIRE_OK(window.jobs.start({.workerCount = 0}));
        for (int frame = 0; frame < 4; ++frame) {
            window.frame(file);
            const auto &record = kit::require_kit().record();
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record.find("picture_canvas"));
            CHECK(record.text_of(item) == "No worker is available to open this picture.");
            CHECK(window.jobs.stats().scheduled == 0);
        }
    }

    TEST_CASE("picture_tab - a real read failure stays visible without repeating the read") {
        picture_window window;
        window.project.import("map.png", 128, core::rgba8{10, 20, 30, 255});
        auto stale = window.project.record("map.png");
        stale.payloadHash = stale.payloadHash == 1 ? 2 : 1;
        const auto failed = [] {
            const auto &record = kit::require_kit().record();
            const auto *item = record.find("picture_canvas");
            return item && record.text_of(*item) == "Could not read the imported picture.";
        };
        REQUIRE(editor_test::step_until([&] { window.frame(stale); }, failed));
        for (int frame = 0; frame < 3; ++frame) {
            window.frame(stale);
            CHECK(failed());
        }
        CHECK(window.jobs.stats().scheduled == 1);
    }

    TEST_CASE("picture_tab - the whole picture and the visible tiles share the 64 MiB limit") {
        picture_view view = {};
        view.resize({{0, 0}, {4096, 4096}}, {4096, 4096}, 0);
        const auto grid = picture_tiles::visible(view, false);
        const auto count = grid.limit - grid.begin;
        CHECK((count.x * count.y + 1) * 256u * 256u * 4u <= 64u * 1024u * 1024u);
    }

    TEST_CASE("picture_tab - each zoom frame covers the visible picture exactly once until the new level is ready") {
        picture_window window;
        window.project.import("map.png", 1024, core::rgba8{10, 20, 30, 128});
        const auto file = window.project.record("map.png");
        auto &backend = *window.project.renderer().imgui();
        const u32 before = backend.texture_count();
        const kit::rect fit = {{24, 56}, {536, 568}};
        const kit::rect zoomed = {{12, 44}, {548, 580}};
        window.scope.set_mouse(fit.centre(), false);
        usize count = 0;
        const auto draw = [&](kit::rect area) {
            window.frame(file);
            count = picture_quads(area);
        };
        REQUIRE(editor_test::step_until([&] { draw(fit); }, [&] { return count == 4; }));

        // Start a new level, reverse it with a read outstanding, then let the second zoom finish.
        ImGui::GetIO().AddMouseWheelEvent(0, 1);
        draw(zoomed);
        REQUIRE(count == 4);
        window.tab.fit();
        draw(fit);
        REQUIRE(count == 4);
        ImGui::GetIO().AddMouseWheelEvent(0, 1);
        REQUIRE(editor_test::step_until([&] {
            draw(zoomed);
            CHECK((count == 4 || count == 16));
            if (window.budget.submitted) {
                CHECK(count == 4);
            }
        }, [&] { return count == 16; }));

        // Only the middle four tiles remain at this magnification. Fit exposes all four strips.
        ImGui::GetIO().AddMouseWheelEvent(0, 6);
        draw(zoomed);
        REQUIRE(count == 4);
        window.tab.fit();
        draw(fit);
        REQUIRE(count == 8);
        REQUIRE(editor_test::step_until([&] {
            draw(fit);
            CHECK((count == 8 || count == 4));
        }, [&] { return count == 4; }));
        CHECK(backend.texture_count() == before + 5);
        window.tab.clear(window.project.context());
        CHECK(backend.texture_count() == before);
    }

    TEST_CASE("asset_pictures - #487 a slot and its grid share one read independent of Assets and Properties") {
        picture_project project = {};
        project.import("grass.png", 256, core::rgba8{10, 200, 30, 255});
        const auto grass = project.record("grass.png");
        asset_pictures picker(picture_user::PICKER);
        (void) tiles_frame(project, picker, {grass, grass}, 72);
        CHECK(picker.reading() == 1);
        const auto ids = wait_for_pictures(project, picker, {grass, grass}, 72);
        CHECK(ids[0] == ids[1]);
        const auto slot = asset_pictures::picture_id(grass.id, picture_user::PICKER);
        CHECK(slot != asset_pictures::picture_id(grass.id));
        CHECK(slot != asset_pictures::picture_id(grass.id, picture_user::PROPERTIES));
        CHECK(slot != asset_pictures::picture_id(grass.id, picture_user::PROJECT_ICON));
        CHECK(project.renderer().find_texture(slot).is_valid());
        picker.clear(project.context());
        CHECK_FALSE(project.renderer().find_texture(slot).is_valid());
    }

    TEST_CASE("asset_pictures - Properties and a tile own different pictures of the same texture") {
        picture_project project = {};
        project.import("grass.png", 256, core::rgba8{10, 200, 30, 255});
        const assets::asset_record grass = project.record("grass.png");
        asset_pictures tiles{};
        asset_pictures properties(picture_user::PROPERTIES);
        const u64 tile = wait_for_pictures(project, tiles, {grass}, 72)[0];
        const u64 large = wait_for_pictures(project, properties, {grass}, 200)[0];
        CHECK(large != tile);
        CHECK(properties.bytes() > tiles.bytes());
        CHECK(tiles_frame(project, properties, {grass}, 200)[0] == large);
        properties.clear(project.context());
        CHECK(project.renderer().find_texture(asset_pictures::picture_id(grass.id)).is_valid());
        CHECK(tiles_frame(project, tiles, {grass}, 72)[0] == tile);
        tiles.clear(project.context());
    }

    TEST_CASE("project_icon - a chosen picture is read, and an empty path or a lost picture has none") {
        picture_project project = {};
        project.import("logo.png", 256, core::rgba8{10, 200, 30, 255});
        project_icon icon = {};
        project_icon_look look = {};
        const auto wait_for = [&](std::string_view path) {
            // Not the last call's picture: step_until takes no step when there is one already.
            look = {};
            REQUIRE(editor_test::step_until([&] {
                look = icon.show(project.context(), path, 128);
                project.editor().end_frame();
            }, [&] {
                return look.texture != 0;
            }));
            CHECK_FALSE(look.missing);
            return look.texture;
        };
        const u64 chosen = wait_for("assets://logo.png");
        // Conjure's icon is drawn, not read (draw_project_icon).
        look = icon.show(project.context(), "", 128);
        CHECK_FALSE(look.missing);
        CHECK(look.texture == 0);
        project.editor().end_frame();
        CHECK(wait_for("assets://logo.png") == chosen);
        look = icon.show(project.context(), "assets://gone.png", 128);
        CHECK(look.missing);
        CHECK(look.texture == 0);
        project.editor().end_frame();
    }

    TEST_CASE("asset_pictures - a read scheduled inline skips the file and retries on a worker") {
        picture_project project = {};
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        const assets::asset_record grass = project.record("grass.png");
        asset_pictures properties(picture_user::PROPERTIES);
        auto &context = project.context();
        properties.begin(context, 72);
        CHECK(properties.show(context, grass.id, grass.payloadHash) == 0);
        // The job system's inline fallback also runs when its queue is full.
        core::jobs::job_system inlineJobs = {};
        auto *workers = std::exchange(context.engine_context().jobs, &inlineJobs);
        properties.end(context);
        context.engine_context().jobs = workers;
        properties.begin(context, 72);
        CHECK(properties.uploaded() == 0);
        CHECK(properties.reading() == 0);
        CHECK(wait_for_pictures(project, properties, {grass}, 72)[0] != 0);
        properties.clear(context);
    }

    TEST_CASE("asset_pictures - a texture on screen gets its picture, read small, and gives it back") {
        picture_project project = {};
        project.import("grass.png", 256, core::rgba8{10, 200, 30, 255});
        project.import("stone.png", 16, core::rgba8{90, 90, 90, 255});
        const u32 before = project.renderer().imgui()->texture_count();
        asset_pictures pictures{};
        const assets::asset_record grass = project.record("grass.png");
        // Nothing at first: the tile keeps its icon while a job reads.
        CHECK(tiles_frame(project, pictures, {grass}, 72) == std::vector<u64>{0});
        CHECK(pictures.reading() == 1);
        CHECK(wait_for_pictures(project, pictures, {grass}, 72)[0] != 0);
        // The level of 128 and those below it, not the 256 of the file; and only what was asked for.
        CHECK(pictures.uploaded() == 1);
        CHECK(pictures.bytes() == u64{(16384 + 4096 + 1024 + 256 + 64 + 16 + 4 + 1) * 4});
        CHECK(project.renderer().imgui()->texture_count() == before + 1);
        // The game's own copy of the texture is not made by it.
        CHECK_FALSE(project.renderer().find_texture(grass.id).is_valid());
        // A smaller file is taken whole.
        const assets::asset_record stone = project.record("stone.png");
        (void) wait_for_pictures(project, pictures, {grass, stone}, 72);
        CHECK(pictures.uploaded() == 2);
        // Larger tiles read every picture again.
        CHECK(tiles_frame(project, pictures, {grass}, 200) == std::vector<u64>{0});
        CHECK(pictures.bytes() == 0);
        (void) wait_for_pictures(project, pictures, {grass}, 200);
        CHECK(pictures.bytes() > u64{256} * 256 * 4);
        const assets::asset_id picture = asset_pictures::picture_id(grass.id);
        CHECK(project.renderer().find_texture(picture).is_valid());
        pictures.clear(project.context());
        CHECK(pictures.bytes() == 0);
        CHECK(pictures.uploaded() == 0);
        // Off the graphics card too, not only out of ImGui's hands.
        CHECK_FALSE(project.renderer().find_texture(picture).is_valid());
        CHECK(project.renderer().imgui()->texture_count() == before);
    }

    TEST_CASE("asset_pictures - a reimport reads the picture again and shows the old one until then") {
        picture_project project = {};
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        asset_pictures pictures{};
        const assets::asset_record first = project.record("grass.png");
        const u64 shown = wait_for_pictures(project, pictures, {first}, 72)[0];
        const u64 bytes = pictures.bytes();
        project.import("grass.png", 16, core::rgba8{200, 10, 30, 255});
        const assets::asset_record second = project.record("grass.png");
        REQUIRE(second.id == first.id);
        REQUIRE(second.payloadHash != first.payloadHash);
        CHECK(tiles_frame(project, pictures, {second}, 72) == std::vector<u64>{shown});
        CHECK(pictures.reading() == 1);
        REQUIRE(editor_test::step_until([&] {
            CHECK(tiles_frame(project, pictures, {second}, 72) == std::vector<u64>{shown});
        }, [&] {
            return pictures.bytes() != bytes;
        }));
        CHECK(pictures.uploaded() == 1);
        CHECK(pictures.bytes() == u64{(256 + 64 + 16 + 4 + 1) * 4});
        // Read once: nothing more is asked for.
        (void) tiles_frame(project, pictures, {second}, 72);
        CHECK(pictures.reading() == 0);
    }

    TEST_CASE("asset_pictures - the memory has a limit: what is on screen stays, what was seen longest ago goes") {
        picture_project project = {};
        // Just under two times the side asked for: the most a picture can take, so that 48 reach the limit.
        constexpr usize COUNT = 52;
        std::vector<assets::asset_record> textures = {};
        for (usize index = 0; index < COUNT; ++index) {
            const std::string name = std::format("t{:02}.png", index);
            project.import(name, 511, core::rgba8{static_cast<u8>(index), 0, 0, 255});
            textures.push_back(project.record(name));
        }
        asset_pictures pictures{};
        std::vector<u64> shown = {};
        // All on screen: they fill up to the limit, and the rest keep their icons.
        REQUIRE(editor_test::step_until([&] {
            shown = tiles_frame(project, pictures, textures, asset_pictures::MAX_SIDE);
        }, [&] {
            return pictures.reading() == 0 && pictures.uploaded() > 40;
        }));
        const usize full = pictures.uploaded();
        CHECK(full < COUNT);
        for (int frame = 0; frame < 5; ++frame) {
            shown = tiles_frame(project, pictures, textures, asset_pictures::MAX_SIDE);
        }
        CHECK(pictures.uploaded() == full);
        CHECK(shown.front() != 0);
        CHECK(shown.back() == 0);
        // Scrolled to the last ones: they get their pictures, for which others went.
        const std::vector<assets::asset_record> last(textures.end() - 6, textures.end());
        (void) wait_for_pictures(project, pictures, last, asset_pictures::MAX_SIDE);
        CHECK(pictures.uploaded() <= full);
        // What the pictures count is what the renderer holds: those that went are off the graphics card.
        const auto held = std::count_if(textures.begin(), textures.end(), [&](const assets::asset_record &record) {
            return project.renderer().find_texture(asset_pictures::picture_id(record.id)).is_valid();
        });
        CHECK(static_cast<usize>(held) == pictures.uploaded());
        pictures.clear(project.context());
    }

    TEST_CASE("asset_pictures - their number has a limit too, for small pictures that would never fill the memory") {
        picture_project project = {};
        constexpr usize COUNT = asset_pictures::MAX_PICTURES + 8;
        for (usize index = 0; index < COUNT; ++index) {
            const std::filesystem::path path = project.directory() / "assets" / std::format("t{:03}.png", index);
            (void) editor_test::write_tiny_png(path);
        }
        assets::asset_database &database = *project.context().asset_database();
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(*project.context().engine_context().jobs));
        // Without the engine's own content, which its mount lists too.
        std::vector<assets::asset_record> textures = database.records();
        std::erase_if(textures, [&database](const assets::asset_record &record) {
            return database.mounts()[record.mountIndex].name != "assets";
        });
        REQUIRE(textures.size() == COUNT);
        asset_pictures pictures{};
        REQUIRE(editor_test::step_until([&] {
            (void) tiles_frame(project, pictures, textures, 72);
            CHECK(pictures.uploaded() <= asset_pictures::MAX_PICTURES);
        }, [&] {
            return pictures.uploaded() == asset_pictures::MAX_PICTURES;
        }));
        for (int frame = 0; frame < 5; ++frame) {
            (void) tiles_frame(project, pictures, textures, 72);
        }
        CHECK(pictures.uploaded() == asset_pictures::MAX_PICTURES);
        CHECK(pictures.reading() == 0);
        // The last ones scrolled to: they get theirs, and the number stays.
        const std::vector<assets::asset_record> last(textures.end() - 8, textures.end());
        (void) wait_for_pictures(project, pictures, last, 72);
        CHECK(pictures.uploaded() == asset_pictures::MAX_PICTURES);
        pictures.clear(project.context());
    }

    TEST_CASE("asset_pictures - a reimport that has no picture gives the icon back, not the picture of before") {
        picture_project project = {};
        project.import("cover.png", 64, core::rgba8{10, 200, 30, 255});
        asset_pictures pictures{};
        (void) wait_for_pictures(project, pictures, {project.record("cover.png")}, 72);
        // Transparent all over now: an empty tile would say less than the icon.
        project.import("cover.png", 64, core::rgba8{255, 255, 255, 0});
        const assets::asset_record now = project.record("cover.png");
        std::vector<u64> shown = {1};
        REQUIRE(editor_test::step_until([&] {
            shown = tiles_frame(project, pictures, {now}, 72);
        }, [&] {
            return shown.front() == 0;
        }));
        CHECK(pictures.uploaded() == 0);
        CHECK(pictures.bytes() == 0);
        CHECK_FALSE(project.renderer().find_texture(asset_pictures::picture_id(now.id)).is_valid());
        // Nor is it asked for again.
        for (int frame = 0; frame < 3; ++frame) {
            CHECK(tiles_frame(project, pictures, {now}, 72) == std::vector<u64>{0});
            CHECK(pictures.reading() == 0);
        }
    }

    TEST_CASE("asset_pictures - a sprite drawn in a part of its texture alone has a picture") {
        picture_project project = {};
        // Opaque in the bottom 16 of 48 rows, which the mips' averages never reach; and one texel of many.
        core::image tuft(48, 48);
        for (u32 y = 32; y < 48; ++y) {
            for (u32 x = 0; x < 48; ++x) {
                tuft.set_pixel(x, y, core::rgba8{20, 160, 40, 255});
            }
        }
        core::image dot(64, 64);
        dot.set_pixel(40, 21, core::rgba8{255, 255, 255, 255});
        std::vector<assets::asset_record> sprites = {};
        for (const auto &[name, picture] : {std::pair<const char *, const core::image &>{"tuft.png", tuft},
               std::pair<const char *, const core::image &>{"dot.png", dot}}) {
            CONJURE_REQUIRE_OK(picture.save_png(project.directory() / "assets" / name));
            (void) project.editor().ok("asset.import", core::json::object({{"source", name}}));
            sprites.push_back(project.record(name));
        }
        asset_pictures pictures{};
        (void) wait_for_pictures(project, pictures, sprites, 72);
        CHECK(pictures.uploaded() == 2);
        pictures.clear(project.context());
    }

    TEST_CASE("asset_pictures - no picture without a renderer, an import or a cooked file that can be read") {
        picture_project project = {};
        project.import("grass.png", 64, core::rgba8{10, 200, 30, 255});
        const assets::asset_record grass = project.record("grass.png");
        asset_pictures pictures{};
        assets::asset_record never = grass;
        never.payloadHash = 0;
        CHECK(tiles_frame(project, pictures, {never}, 72) == std::vector<u64>{0});
        CHECK(pictures.reading() == 0);
        // The engine's own renderer has no ImGui renderer to draw with.
        project.editor().use_window_renderer(false);
        CHECK(tiles_frame(project, pictures, {grass}, 72) == std::vector<u64>{0});
        CHECK(pictures.reading() == 0);
        project.editor().use_window_renderer(true);
        // A hash the cooked file does not have: another import's file is never shown as this one's.
        assets::asset_record other = grass;
        other.payloadHash ^= 1;
        CHECK(tiles_frame(project, pictures, {other}, 72) == std::vector<u64>{0});
        REQUIRE(editor_test::step_until([&] {
            pictures.begin(project.context(), 72);
        }, [&] {
            return pictures.reading() == 0;
        }));
        CHECK(pictures.uploaded() == 0);
        // The right one is read as soon as it is asked for.
        (void) wait_for_pictures(project, pictures, {grass}, 72);
        pictures.clear(project.context());
    }

    TEST_CASE("sprite_sheet_window - its preview is a texture of its own while the window is open") {
        picture_project project = {};
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        const auto grass = project.record("grass.png").id;
        asset_properties_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] {
            panel.update(project.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(project.context());
                ImGui::SetNextWindowSize(ImVec2(900.0f, 700.0f), ImGuiCond_Always);
                panel.draw(project.context());
            }
            scope.end_frame();
            project.editor().end_frame();
        };
        const auto press = [&](std::string_view key) {
            ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find(key)).id);
            draw();
            draw();
        };
        panel.show(grass, true);
        REQUIRE(editor_test::step_until(draw, [&] {
            return uiKit.kit().record().find("cut_sheet") != nullptr && project.renderer().find_texture(
              asset_pictures::picture_id(grass, picture_user::PROPERTIES)
            ).is_valid();
        }));
        draw();
        const auto &imgui = CONJURE_REQUIRE_NOT_NULL(project.renderer().imgui());
        const u32 before = imgui.texture_count();
        // Opened again, the picture is read and shown again.
        for (int time = 0; time < 2; ++time) {
            CAPTURE(time);
            press("cut_sheet");
            REQUIRE(editor_test::step_until(draw, [&] { return imgui.texture_count() == before + 1; }));
            draw();
            CHECK(imgui.texture_count() == before + 1);
            press("cancel");
            draw();
            CHECK(imgui.texture_count() == before);
        }
    }

    TEST_CASE("asset_properties_panel - changing or closing the file releases its preview") {
        picture_project project = {};
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        project.import("stone.png", 128, core::rgba8{80, 90, 100, 255});
        const auto grass = project.record("grass.png").id;
        const auto stone = project.record("stone.png").id;
        asset_properties_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] {
            panel.update(project.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(project.context());
                ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
                panel.draw(project.context());
            }
            scope.end_frame();
            project.editor().end_frame();
        };
        const auto uploaded = [&](assets::asset_id id) {
            return project.renderer().find_texture(asset_pictures::picture_id(id, picture_user::PROPERTIES)).is_valid();
        };
        panel.show(grass, true);
        REQUIRE(editor_test::step_until(draw, [&] { return uploaded(grass); }));
        panel.show(stone, true);
        draw();
        CHECK_FALSE(uploaded(grass));
        REQUIRE(editor_test::step_until(draw, [&] { return uploaded(stone); }));
        panel.set_open(false);
        panel.update(project.context());
        CHECK_FALSE(uploaded(stone));
    }

    TEST_CASE("asset_browser_panel - a texture's tile shows its picture, and the list gives it back") {
        picture_project project = {};
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        project.context().user_settings().assetsView = assets_view::TILES;
        renderer::imgui_renderer &imgui = *project.renderer().imgui();
        const u32 before = imgui.texture_count();
        asset_browser_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // True when a draw command of the last frame draws with a texture of the renderer's.
        const auto draws_picture = [] {
            for (const ImDrawList *list : ImGui::GetDrawData()->CmdLists) {
                for (const ImDrawCmd &command : list->CmdBuffer) {
                    if (command.ElemCount != 0 && command.GetTexID() != ImGui::GetIO().Fonts->TexID) {
                        return true;
                    }
                }
            }
            return false;
        };
        const auto draw = [&] {
            panel.update(project.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(project.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(900.0f, 500.0f), ImGuiCond_Always);
                panel.draw(project.context());
            }
            scope.end_frame();
            project.editor().end_frame();
        };
        draw();
        CHECK_FALSE(draws_picture());
        REQUIRE(editor_test::step_until(draw, draws_picture));
        CHECK(imgui.texture_count() == before + 1);
        // Back to the list: nothing of the tiles is kept.
        const kit::frame_record &record = kit::require_kit().record();
        std::optional<u32> list = std::nullopt;
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::TOGGLE && record.text_of(item) == "List") {
                list = item.id;
            }
        }
        REQUIRE(list.has_value());
        ImGui::ActivateItemByID(*list);
        draw();
        draw();
        CHECK(project.context().user_settings().assetsView == assets_view::LIST);
        CHECK(imgui.texture_count() == before);
        CHECK_FALSE(draws_picture());
    }

    TEST_CASE("asset_browser_panel - the question about a missing texture gives the pictures of its choices back") {
        picture_project project = {};
        project.import("gone.png", 64, core::rgba8{200, 10, 30, 255});
        project.import("grass.png", 128, core::rgba8{10, 200, 30, 255});
        const auto gone = project.record("gone.png").id;
        const auto choice = asset_pictures::picture_id(project.record("grass.png").id, picture_user::PICKER);
        const auto sprite = core::json::object({{"texture", gone.to_string()}});
        (void) project.editor().ok("entity.create", core::json::object({
          {"name", "Sprite"},
          {"components", core::json::object({{"conjure.renderer.sprite", sprite}})},
        }));
        std::error_code failure = {};
        REQUIRE(std::filesystem::remove(project.directory() / "assets" / "gone.png", failure));
        imgui_frame_scope scope(math::vec2(1920.0f, 1500.0f));
        editor_test::ui_kit uiKit;
        // In a workspace, whose fields and questions share one picker.
        editor_workspace workspace = {};
        workspace.create_default_panels(project.context());
        const auto draw = [&] {
            workspace.update(project.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(project.context());
                workspace.draw(project.context());
            }
            scope.end_frame();
            project.editor().end_frame();
        };
        draw();
        draw();
        auto &panel = CONJURE_REQUIRE_NOT_NULL(
          dynamic_cast<asset_browser_panel *>(workspace.find_panel(asset_browser_panel::REGISTRY_NAME))
        );
        panel.request_delete(project.context(), gone.to_string(), "assets://gone.png");
        REQUIRE(panel.has_pending_missing_delete());
        draw();
        draw();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find("alternative")).id);
        REQUIRE(editor_test::step_until(draw, [&] {
            return project.renderer().find_texture(choice).is_valid();
        }));
        panel.cancel_missing_delete();
        draw();
        draw();
        CHECK_FALSE(project.renderer().find_texture(choice).is_valid());
    }
}

#endif
