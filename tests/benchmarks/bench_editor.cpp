// Editor scenarios (docs/design/04b_editor_widget_kit.md 3.16.10 item 4, 3.16.2 "Cost"): the frame budgets of the
// widget kit, measured on a headless editor (null platform, rhi and audio, scripting on the null host) over a scratch
// project and drawn by the editor's own UI code in an ImGui frame without a renderer backend (imgui_frame_scope:
// ImGui::Render builds the draw lists nobody consumes), with the bundled fonts the build installs next to the
// executables, in Midnight at 100 %.
//
// - editor.default_layout_frame: the default layout in the editor's 1600 x 867 client area (3.16.3) at the mockup's
//   moment of the Grid Sweeper scene (Cell (19) selected, play paused, four pins, a console line of every level),
//   with the panels the mockup shows in front of their nodes. One iteration is one UI frame of the editor layer: its
//   update, the ImGui frame with the workspace, Render and the frame end. Its items are the most vertices a measured
//   frame drew; the row fails when a measured frame drew none or more than DEFAULT_LAYOUT_VERTEX_LIMIT, 1.3 times the
//   count measured when the gate was set (3.16.12).
// - editor.hierarchy_frame_10k / _100k: the Hierarchy alone in its 262 x 538 column over 10,000 or 100,000 root
//   entities (the most rows a tree can have), the middle one selected and scrolled to; one steady frame of its update
//   and draw. The row fails when a measured frame drew no row or more rows than its view holds: the clipper keeps the
//   cost flat. 3.16.10's "under 0.15 ms at any entity count" is this steady frame (3.16.12). The 100,000 row also
//   reports a REBUILD phase, never gated: frames with one structural change each (the first two roots trade places),
//   so every one rebuilds the tree's rows, a walk of every entity. The row fails when a frame of the phase did not
//   rebuild once or drew no row.
// - editor.console_frame: the Console alone in the bottom right dock (653 x 236) over 10,000 lines of code text with
//   ligatures, steady: the shaped runs of the lines it shows are cached, so a measured frame shapes none.
// - editor.console_scroll_ligatures: the same console scrolled by one view per frame, so every line it shows is new
//   to the shaped-run cache and runs Fira Code's ligature pass: the pass's worst case. The row fails when a measured
//   frame shaped no run. Both console rows fail when a measured frame drew no line or more than the dock holds, and
//   when Fira Code's ligatures are not active.

#include "bench_support.h"

#include "editor/core/scene_view_items.h"
#include "editor/kit/typography.h"

#include "conjure/bench/benchmark.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/console_panel.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"
#include "conjure/editor/ui/theme_applier.h"
#include "conjure/engine/application.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef CONJURE_BENCH_EDITOR_COMMANDS_DIR
    #define CONJURE_BENCH_EDITOR_COMMANDS_DIR ""
#endif

using namespace conjure;
using namespace conjure::bench;
using namespace conjure::bench::support;

namespace {

    /// <summary>
    /// The editor's client area at 100 % (3.16.3: the mockup's artboard less the operating system's caption).
    /// </summary>
    const math::vec2 EDITOR_CLIENT(1600.0f, 867.0f);

    /// <summary>
    /// The Hierarchy column of the default layout (3.16.3) and where it starts, below the menu bar and the toolbar.
    /// </summary>
    const math::vec2 HIERARCHY_COLUMN(262.0f, 538.0f);
    const math::vec2 HIERARCHY_ORIGIN(0.0f, 68.0f);

    /// <summary>
    /// The bottom right dock of the default layout (3.16.3), where the Console is.
    /// </summary>
    const math::vec2 CONSOLE_DOCK(653.0f, 236.0f);
    const math::vec2 CONSOLE_ORIGIN(947.0f, 607.0f);

    // The guids tests/editor/data/commands/build_grid_sweeper.json gives the board and the camera.
    constexpr std::string_view BOARD = "74fcd624-2d0f-5f74-99c9-c4b8a9ed367d";
    constexpr std::string_view CAMERA = "433b4e5a-4d2e-511f-8b6a-eb9ea80c88fe";
    constexpr std::string_view GRID_SWEEPER_FILE = "build_grid_sweeper.json";

    // The panels the mockup shows in front of their nodes (the structural comparison's choice, 3.16.10 item 5).
    constexpr std::array<std::string_view, 5> MOCKUP_FRONT_PANELS = {
        "viewport", "hierarchy", "inspector", "persist", "console",
    };

    /// <summary>
    /// The default layout's vertex gate (3.16.10 item 4: no more than 1.3 times today's vertices). The stock-ImGui UI
    /// that "today" meant when the budget was written no longer exists, so the reference is the kit's own frame as
    /// measured when the gate was set (3.16.12): DEFAULT_LAYOUT_VERTICES, and the row fails above 1.3 times that.
    /// It follows the approved look, as the layout's reference pictures do: 14,930 at first, then the redrawn icons
    /// added about 4,300 and the components' checkboxes about 700.
    /// </summary>
    constexpr u64 DEFAULT_LAYOUT_VERTICES = 19628;
    constexpr u64 DEFAULT_LAYOUT_VERTEX_LIMIT = DEFAULT_LAYOUT_VERTICES * 13 / 10;

    /// <summary>
    /// The most tree rows the Hierarchy's 538 px column can show (22 px rows), with the clipper's margin: a frame that
    /// drew more was not clipped.
    /// </summary>
    constexpr u32 HIERARCHY_ROW_LIMIT = 64;

    /// <summary>
    /// The most log lines the Console's 236 px dock can show (19 px rows), with the clipper's margin.
    /// </summary>
    constexpr u32 CONSOLE_ROW_LIMIT = 32;

    constexpr u32 CONSOLE_LINE_COUNT = 10000;

    // Frames before a scenario measures: the dock layout, the toolbar's centred cluster, the fonts loaded at a frame
    // end, a reveal's scroll (REVEAL_FRAMES) and the caches' first fills all settle in them.
    constexpr u32 SETTLE_FRAMES = 8;

    // How long a request may wait for an asynchronous reply, as the editor tests' fixture allows.
    constexpr f64 REPLY_TIMEOUT_SECONDS = 30.0;

    /// <summary>
    /// The fewest and the most of a count over the measured iterations of a scenario (bench_context::is_timing), so a
    /// check holds for every measured frame, not the warm-up's.
    /// </summary>
    struct count_range {
        u64 fewest = ~u64{0};
        u64 most = 0;
        u32 frames = 0;

        void add(u64 count) noexcept {
            fewest = count < fewest ? count : fewest;
            most = count > most ? count : most;
            ++frames;
        }

        /// <summary>
        /// True when every measured frame counted from 'least' to 'limit'; false when none was measured.
        /// </summary>
        [[nodiscard]] bool within(u64 least, u64 limit) const noexcept {
            return frames > 0 && fewest >= least && most <= limit;
        }
    };

    /*-----------------------------------------------------------------------*/
    // The headless editor

    /// <summary>
    /// A headless editor over a scratch project with an empty scene open, and a client that sends it requests as an
    /// agent would (dispatched at once, or frames pumped until an asynchronous reply arrives). Anything that goes wrong
    /// is kept as the problem the scenario fails with.
    /// </summary>
    class editor_fixture final {
        private:
            scratch_directory mProject = {};
            scratch_directory mUserConfig = {};
            editor::editor_application mApplication = {};
            std::optional<editor::protocol_response> mCaptured = std::nullopt;
            std::string mProblem = {};
            u32 mClientId = 0;
            i64 mNextId = 1;
            bool mInitialised = false;

        public:
            editor_fixture();
            ~editor_fixture();

            editor_fixture(const editor_fixture &) = delete;
            editor_fixture &operator=(const editor_fixture &) = delete;

        public:
            [[nodiscard]] bool ok() const noexcept {
                return mProblem.empty();
            }

            [[nodiscard]] const std::string &problem() const noexcept {
                return mProblem;
            }

            [[nodiscard]] editor::editor_context &context() noexcept {
                return mApplication.context();
            }

            /// <summary>
            /// Sends one request and returns its result; nullopt (and the problem kept) when it failed or never
            /// answered, or when an earlier step failed.
            /// </summary>
            std::optional<core::json::document> request(
              std::string_view command,
              core::json::document args = core::json::document::object()
            );

            /// <summary>
            /// Pumps engine frames; false (and the problem kept) when one failed.
            /// </summary>
            bool pump(u32 frames);

            /// <summary>
            /// Runs a command file of tests/editor/data/commands through the headless runner; false (and the problem
            /// kept) when it could not be read or a request failed.
            /// </summary>
            bool run_command_file(std::string_view name);

            /// <summary>
            /// Keeps the first problem of the scenario.
            /// </summary>
            void note_problem(std::string problem);
    };

    editor_fixture::editor_fixture() {
        const std::string projectJson =
          "{\n  \"schema_version\": 1,\n  \"name\": \"bench_editor\",\n  \"assets_root\": \"assets\"\n}\n";
        if (!mProject.write_text("project.cnjr", projectJson) || !mProject.write_text("assets/scenes/.keep", "") ||
            !mProject.write_text("assets/prefabs/.keep", "")) {
            note_problem("the scratch project could not be written");
            return;
        }

        editor::editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn"};
        options.userConfigDirectory = mUserConfig.path();
        options.projectPath = mProject.path();
        options.timeoutSeconds = REPLY_TIMEOUT_SECONDS;
        options.recordRecentProjects = false;
        // The scratch project is the benchmark's own: answered for this editor only, as --trust-project does. No
        // trust store is named, so nothing is remembered anywhere (04_editor.md D27).
        options.trustProject = true;
        const core::result<void> initialised = mApplication.initialise(options, {});
        if (!initialised.has_value()) {
            note_problem("the headless editor did not start: " + initialised.get_error().to_string());
            return;
        }
        mInitialised = true;
        mClientId = context().events().register_client([](const editor::protocol_event &) {});
        context().register_response_sink(mClientId, [this](const editor::protocol_response &response) {
            mCaptured = response;
        });
        (void) request(
          "scene.new",
          core::json::object({{"name", "bench_scene"}, {"path", "scenes/bench.scene.json"}})
        );
    }

    editor_fixture::~editor_fixture() {
        if (mInitialised) {
            context().unregister_response_sink(mClientId);
            context().events().unregister_client(mClientId);
        }
        mApplication.shutdown();
    }

    std::optional<core::json::document> editor_fixture::request(std::string_view command, core::json::document args) {
        if (!ok()) {
            return std::nullopt;
        }
        editor::protocol_request outgoing = {};
        outgoing.id = editor::make_id(mNextId++);
        outgoing.command = std::string(command);
        outgoing.args = std::move(args);
        outgoing.clientId = mClientId;
        mCaptured.reset();
        std::optional<editor::protocol_response> response = context().dispatcher().dispatch(outgoing);

        // An asynchronous reply arrives through the sink some frames later; the dispatcher's own timeout answers a
        // request that waits too long, and twice that ends the wait for a dispatcher that never answers.
        const f64 waitStart = mApplication.engine().clock().now_seconds();
        while (!response.has_value()) {
            if (!pump(1)) {
                return std::nullopt;
            }
            if (mCaptured.has_value()) {
                response = std::move(mCaptured);
                mCaptured.reset();
            } else if (mApplication.engine().clock().now_seconds() - waitStart > REPLY_TIMEOUT_SECONDS * 2.0) {
                note_problem(std::format("'{}' never answered", command));
                return std::nullopt;
            }
        }
        if (!response->ok) {
            note_problem(std::format(
              "'{}' failed: {} {}",
              command,
              editor::to_string(response->errorCode),
              response->errorMessage
            ));
            return std::nullopt;
        }
        return std::move(response->result);
    }

    bool editor_fixture::pump(u32 frames) {
        for (u32 frame = 0; frame < frames && ok(); ++frame) {
            const core::result<void> stepped = mApplication.pump_frame();
            if (!stepped.has_value()) {
                note_problem("an editor frame failed: " + stepped.get_error().to_string());
            }
        }
        return ok();
    }

    bool editor_fixture::run_command_file(std::string_view name) {
        if (!ok()) {
            return false;
        }
        const std::filesystem::path file = std::filesystem::path(CONJURE_BENCH_EDITOR_COMMANDS_DIR) / name;
        core::result<std::vector<editor::protocol_request>> requests = editor::headless_runner::load_command_file(file);
        if (!requests.has_value()) {
            note_problem(std::format("'{}' could not be read: {}", name, requests.get_error().to_string()));
            return false;
        }
        std::ostringstream sink = {};
        editor::headless_runner runner = {};
        const editor::exec_summary summary = runner.run_requests(mApplication, requests.value(), sink, false);
        if (summary.failed != 0) {
            note_problem(std::format("'{}' had {} failed request(s)", name, summary.failed));
            return false;
        }
        return true;
    }

    void editor_fixture::note_problem(std::string problem) {
        if (mProblem.empty()) {
            mProblem = std::move(problem);
        }
    }

    /*-----------------------------------------------------------------------*/
    // Fixtures of the scenarios

    /// <summary>
    /// Raises the global log level to ERR while a fixture is built: on the null script host the Grid Sweeper's
    /// classes are not in any loaded assembly, which play.start reports as one WARN per class, and the report lines on
    /// standard output should not be interleaved with expected warnings. The level the run set is back afterwards.
    /// </summary>
    class quiet_log_scope final {
        private:
            core::log_level mPrevious = core::log_level::WARN;

        public:
            quiet_log_scope() :
                mPrevious(core::log::global_level()) {
                core::log::set_global_level(core::log_level::ERR);
            }

            ~quiet_log_scope() {
                core::log::set_global_level(mPrevious);
            }

            quiet_log_scope(const quiet_log_scope &) = delete;
            quiet_log_scope &operator=(const quiet_log_scope &) = delete;
    };

    /// <summary>
    /// The mockup's moment of the Grid Sweeper scene, as the default layout's structural test builds it: the scene an
    /// agent builds, a disabled cell, a console line of every level, then play with four pins (a field, a component,
    /// an entity, and a field of a cell destroyed in play), two edits in play, play paused and Cell (19) selected.
    /// </summary>
    bool build_grid_sweeper_moment(editor_fixture &fixture) {
        const quiet_log_scope quiet = {};
        if (!fixture.run_command_file(GRID_SWEEPER_FILE)) {
            return false;
        }
        const std::optional<core::json::document> board =
          fixture.request("entity.get", core::json::object({{"entity", BOARD}}));
        if (!board.has_value()) {
            return false;
        }
        std::string cell19 = {};
        std::string cell7 = {};
        std::string cell5 = {};
        usize index = 0;
        for (const core::json::value child : board->root()["children"]) {
            if (index == 19) {
                cell19 = std::string(child.as_string());
            } else if (index == 7) {
                cell7 = std::string(child.as_string());
            } else if (index == 5) {
                cell5 = std::string(child.as_string());
            }
            ++index;
        }
        if (cell19.empty() || cell7.empty() || cell5.empty()) {
            fixture.note_problem("the Grid Sweeper board has fewer than 20 cells");
            return false;
        }

        (void) fixture.request("entity.set_enabled", core::json::object({{"entity", cell5}, {"enabled", false}}));
        editor::console_buffer &console = fixture.context().console();
        console.push(core::log_level::TRACE, "editor", "frame graph rebuilt");
        console.push(core::log_level::DEBUG, "assets", "watching assets://");
        console.push(core::log_level::INFO, "editor", "play started, scene snapshot taken");
        console.push(core::log_level::WARN, "audio", "clip 'audio/flag.ogg' not imported yet, using placeholder");
        console.push(core::log_level::ERR, "script", "CellBehaviour: no board found");
        console.push(core::log_level::FATAL, "renderer", "device lost");

        (void) fixture.request("play.start");
        (void) fixture.request(
          "play.persist",
          core::json::object({{"entity", cell19}, {"path", "transform.position"}})
        );
        (void) fixture.request("play.persist", core::json::object({{"entity", cell19}, {"component", "sprite"}}));
        (void) fixture.request("play.persist", core::json::object({{"entity", CAMERA}}));
        (void) fixture.request(
          "play.persist",
          core::json::object({{"entity", cell7}, {"path", "script.scripts[0].fields.revealed"}})
        );
        (void) fixture.request("entity.destroy", core::json::object({{"entity", cell7}}));
        (void) fixture.request(
          "component.set",
          core::json::object({
            {"entity", cell19},
            {"path", "transform.position"},
            {"value", core::json::array({-1.25f, -0.5f, 0.0f})},
          })
        );
        (void) fixture.request(
          "component.set",
          core::json::object({
            {"entity", cell19},
            {"path", "transform.scale"},
            {"value", core::json::array({1.25f, 1.25f, 1.0f})},
          })
        );
        (void) fixture.request("play.pause");
        (void) fixture.request("selection.set", core::json::object({{"entities", core::json::array({cell19})}}));
        if (fixture.ok() && fixture.context().play().persisted().size() != 4) {
            fixture.note_problem("the Grid Sweeper moment does not hold four pins");
        }
        return fixture.pump(3);
    }

    /// <summary>
    /// 'count' root entities (entity.create_many), the middle one selected; false (and the problem kept) on failure.
    /// </summary>
    bool spawn_roots(editor_fixture &fixture, u32 count) {
        const std::optional<core::json::document> created =
          fixture.request("entity.create_many", core::json::object({{"count", count}, {"nameFormat", "Cell_{i}"}}));
        if (!created.has_value()) {
            return false;
        }
        const core::json::value guids = created->root()["guids"];
        if (!guids.is_array() || guids.size() != count) {
            fixture.note_problem(std::format("entity.create_many made {} of {} entities", guids.size(), count));
            return false;
        }
        const std::string middle(guids[count / 2].as_string());
        return fixture.request("selection.set", core::json::object({{"entities", core::json::array({middle})}}))
          .has_value();
    }

    /// <summary>
    /// 'count' console lines of code text, every one different (so each is a shaped run of its own) and every one
    /// holding the sequences Fira Code's calt joins: ==, !=, ->, <=, >=, &&, ||, <=> and ===.
    /// </summary>
    void push_code_lines(editor::console_buffer &console, u32 count) {
        constexpr std::array<std::string_view, 4> CATEGORIES = {"script", "editor", "physics", "assets"};
        for (u32 index = 0; index < count; ++index) {
            const std::string text = std::format(
              "cell[{}].state == revealed && mines != {} -> flag(x <= {}, y >= {}) || order <=> {} === done",
              index,
              index % 9,
              index % 8,
              index % 7,
              index * 7
            );
            const core::log_level level = index % 5 == 0 ? core::log_level::WARN : core::log_level::INFO;
            console.push(level, CATEGORIES[index % CATEGORIES.size()], text);
        }
    }

    /*-----------------------------------------------------------------------*/
    // UI frames

    /// <summary>
    /// True when the kit's typography holds the bundled fonts the build installs: a scenario drawn with ImGui's
    /// built-in font would measure other glyphs and fewer vertices.
    /// </summary>
    [[nodiscard]] bool bundled_fonts_loaded(editor::kit::kit_context &kit) {
        return kit.type().built() && kit.type().report().chromeFont;
    }

    /// <summary>
    /// The whole editor UI as the windowed editor runs it, without a window or a renderer: the editor layer (its
    /// kit context, theme applier and workspace) over an ImGui context of the editor's client area.
    /// </summary>
    class layout_frames final {
        private:
            editor_fixture &mFixture;
            editor::ui::imgui_frame_scope mScope;
            editor::ui::editor_layer mLayer;
            bool mAttached = false;

        public:
            explicit layout_frames(editor_fixture &fixture) :
                mFixture(fixture),
                mScope(EDITOR_CLIENT),
                mLayer(fixture.context()) {}

            ~layout_frames() {
                if (mAttached) {
                    mLayer.on_detach(mFixture.context().engine_context());
                }
            }

            layout_frames(const layout_frames &) = delete;
            layout_frames &operator=(const layout_frames &) = delete;

        public:
            /// <summary>
            /// Attaches the layer (the default panels over the project's layout file) and brings the mockup's panels
            /// in front of their nodes; false (and the problem kept) when that failed.
            /// </summary>
            bool attach() {
                const core::result<void> attached = mLayer.on_attach(mFixture.context().engine_context());
                if (!attached.has_value()) {
                    mFixture.note_problem("the editor layer did not attach: " + attached.get_error().to_string());
                    return false;
                }
                mAttached = true;
                editor::ui::editor_workspace *workspace = mLayer.workspace();
                if (workspace == nullptr) {
                    mFixture.note_problem("the editor layer has no workspace");
                    return false;
                }
                frames(SETTLE_FRAMES);
                for (const std::string_view panel : MOCKUP_FRONT_PANELS) {
                    if (!workspace->show_panel(panel)) {
                        mFixture.note_problem(std::format("the default layout has no '{}' panel", panel));
                        return false;
                    }
                    frames(2);
                }
                frames(SETTLE_FRAMES);
                if (!bundled_fonts_loaded(mLayer.kit())) {
                    mFixture.note_problem("the bundled fonts did not load (bin/fonts)");
                    return false;
                }
                return true;
            }

            /// <summary>
            /// One UI frame of the editor layer, as the engine's frame runs it.
            /// </summary>
            void frame() {
                engine::engine_context &engineContext = mFixture.context().engine_context();
                mLayer.on_update(engineContext);
                mScope.begin_frame();
                mLayer.on_imgui(engineContext);
                mScope.end_frame();
                mLayer.on_frame_end(engineContext);
            }

            void frames(u32 count) {
                for (u32 index = 0; index < count; ++index) {
                    frame();
                }
            }

            /// <summary>
            /// The vertices the last frame's draw data holds.
            /// </summary>
            [[nodiscard]] u64 vertices() const noexcept {
                const ImDrawData *drawData = ImGui::GetDrawData();
                return drawData != nullptr && drawData->Valid ? static_cast<u64>(drawData->TotalVtxCount) : 0;
            }
    };

    /// <summary>
    /// One editor panel alone in a window at the place and size the default layout gives it, drawn as the editor layer
    /// draws the workspace: the theme applier styling through a kit context of its own and baking the bundled fonts
    /// into its typography, and the kit context current around the panel's draw.
    /// </summary>
    class panel_frames final {
        private:
            editor_fixture &mFixture;
            editor::ui::editor_panel &mPanel;
            editor::ui::imgui_frame_scope mScope;
            editor::kit::kit_context mKit = {};             // before mThemes, which holds pointers into it
            editor::ui::theme_applier mThemes = {};
            math::vec2 mOrigin = {};
            math::vec2 mSize = {};

        public:
            panel_frames(editor_fixture &fixture, editor::ui::editor_panel &panel, math::vec2 origin, math::vec2 size) :
                mFixture(fixture),
                mPanel(panel),
                mScope(EDITOR_CLIENT),
                mOrigin(origin),
                mSize(size) {
                mThemes.attach_kit(&mKit);
                mThemes.set_typography(&mKit.type());
            }

            ~panel_frames() {
                mThemes.attach_kit(nullptr);
            }

            panel_frames(const panel_frames &) = delete;
            panel_frames &operator=(const panel_frames &) = delete;

        public:
            /// <summary>
            /// Applies the theme and loads the fonts outside a frame, as the editor layer does when it attaches, then
            /// settles; false (and the problem kept) when the bundled fonts did not load.
            /// </summary>
            bool prepare() {
                mThemes.request_refresh();
                (void) mThemes.apply_style(mFixture.context());
                (void) mThemes.load_fonts(mFixture.context());
                frames(SETTLE_FRAMES);
                if (!bundled_fonts_loaded(mKit)) {
                    mFixture.note_problem("the bundled fonts did not load (bin/fonts)");
                    return false;
                }
                return true;
            }

            /// <summary>
            /// One frame of the panel: its update, then the ImGui frame with its window.
            /// </summary>
            void frame() {
                editor::editor_context &context = mFixture.context();
                mPanel.update(context);
                mScope.begin_frame();
                (void) mThemes.apply_style(context);
                {
                    const editor::kit::current_kit_scope current(mKit);
                    mKit.begin_frame();
                    ImGui::SetNextWindowPos(ImVec2(mOrigin.x, mOrigin.y), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(mSize.x, mSize.y), ImGuiCond_Always);
                    mPanel.draw(context);
                    (void) mKit.end_frame();
                }
                mScope.end_frame();
                (void) mThemes.load_fonts(context);
            }

            void frames(u32 count) {
                for (u32 index = 0; index < count; ++index) {
                    frame();
                }
            }

            /// <summary>
            /// The typography the panel's text is drawn with (its fonts, ligatures and shaped-run cache).
            /// </summary>
            [[nodiscard]] const editor::kit::typography &typography() const noexcept {
                return mKit.type();
            }

            /// <summary>
            /// True when the last frame recorded a widget of 'kind' whose text is 'text'.
            /// </summary>
            [[nodiscard]] bool recorded(editor::kit::widget_kind kind, std::string_view text) const {
                const editor::kit::frame_record &record = mKit.record();
                for (const editor::kit::record_item &item : record.items()) {
                    if (item.kind == kind && record.text_of(item) == text) {
                        return true;
                    }
                }
                return false;
            }

            /// <summary>
            /// The child window of the view the last frame recorded as a CONTAINER under 'key'; nullptr when none.
            /// </summary>
            [[nodiscard]] ImGuiWindow *view_window(std::string_view key) const {
                const editor::kit::frame_record &record = mKit.record();
                for (const editor::kit::record_item &item : record.items()) {
                    if (item.kind != editor::kit::widget_kind::CONTAINER || record.key_of(item) != key) {
                        continue;
                    }
                    for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                        if (window->ChildId == item.id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                            return window;
                        }
                    }
                }
                return nullptr;
            }
    };

    /*-----------------------------------------------------------------------*/
    // Scenarios

    // The steady row asks for exactly the same picture. MOVE changes only the eye, REBUILD
    // moves a root. Neither phase includes the edit in the sample. No draw or asset loading.
    void scene_reach_scenario(bench_context &context, bool deep) {
        constexpr u32 OBJECTS = 10000;
        editor_fixture fixture = {};
        if (!fixture.ok()) {
            context.fail(fixture.problem());
            return;
        }
        auto &host = fixture.context();
        auto &scene = host.scene();
        scene::local_bounds cube = {};
        cube.box = math::aabb::from_center_extents(math::vec3(0.0f), math::vec3(1.0f));
        ecs::entity parent = {};
        ecs::entity first = {};
        for (u32 index = 0; index < OBJECTS; ++index) {
            if (!deep || index % scene::MAX_HIERARCHY_DEPTH == 0) {
                parent = ecs::NULL_ENTITY;
            }
            const auto made = scene.create_entity(core::string_id("Box"), parent);
            if (!made.has_value()) {
                context.fail(made.get_error().to_string());
                return;
            }
            scene::local_transform local = {};
            local.position.z = parent.is_null() ? -1500.0f : -50.0f;
            parent = made.value();
            if (index == 0) {
                first = parent;
            }
            if (!scene.set_local_transform(parent, local).has_value() ||
              !scene.world().add<scene::local_bounds>(parent, cube).has_value()) {
                context.fail("could not place a box for the Scene view");
                return;
            }
        }
        auto &camera = host.camera();
        camera.set_look_at(math::vec3(0, 0, 10), math::vec3(0));
        editor::scene_view_items items = {};
        items.collect(host);
        const auto initial = camera.far_plane();
        if (scene.world().entity_count() != OBJECTS || initial < (deep ? 3050.0f : 1500.0f)) {
            context.fail("the Scene view did not reach the last level of its 10000 boxes");
            return;
        }
        const auto stamp = scene.world().version();
        context.set_items(OBJECTS);
        context.measure([&]() { items.collect(host); });
        if (stamp != scene.world().version() || initial != camera.far_plane()) {
            context.fail("a still view placed the scene again or changed its reach");
            return;
        }

        const u32 warmup = context.options().warmupIterations;
        const u32 measured = context.options().measuredIterations;
        std::vector<f64> samples = {};
        samples.reserve(measured);
        for (const bool rebuild : {false, true}) {
            samples.clear();
            auto last = camera.far_plane();
            for (u32 index = 0; index < warmup + measured; ++index) {
                if (rebuild) {
                    scene::local_transform moved = {};
                    moved.position.z = index % 2 == 0 ? -5000.0f : -4000.0f;
                    if (!scene.set_local_transform(first, moved).has_value()) {
                        context.fail("could not move the first root");
                        return;
                    }
                } else {
                    const f32 z = index % 2 == 0 ? 20.0f : 10.0f;
                    camera.set_look_at(math::vec3(0, 0, z), math::vec3(0));
                }
                const u64 start = core::ticks_now();
                items.collect(host);
                const u64 end = core::ticks_now();
                if (camera.far_plane() == last || (!rebuild && stamp != scene.world().version())) {
                    context.fail("stale reach or an unnecessary placement after moving the camera");
                    return;
                }
                last = camera.far_plane();
                if (index >= warmup) {
                    samples.push_back(core::ticks_to_seconds(end - start) * 1000.0);
                }
            }
            context.add_phase(rebuild ? "REBUILD" : "MOVE", samples);
        }
    }

    /// <summary>
    /// The REBUILD phase of the Hierarchy's row: frames that each first make one structural change (the first two
    /// roots trade places), so every one rebuilds the tree's rows, a walk of every entity. It runs after the row's
    /// measured loop, with as many untimed and timed frames as the row; a sample is the change and the frame. The
    /// phase is reported, never gated (3.16.12): a phase has no threshold, where a row of its own would have needed
    /// one. It fails the row when a change was refused or a timed frame did not rebuild once or drew no row.
    /// </summary>
    void rebuild_phase(
      bench_context &context,
      scene::scene &scene,
      editor::ui::hierarchy_panel &panel,
      panel_frames &frames
    ) {
        const u32 warmup = context.options().warmupIterations;
        const u32 measured = context.options().measuredIterations;
        std::vector<f64> samples = {};
        samples.reserve(measured);
        count_range rows = {};
        count_range rebuilds = {};
        for (u32 index = 0; index < warmup + measured; ++index) {
            const u64 start = core::ticks_now();
            const ecs::entity first = scene.roots().front().entity;
            const bool moved = scene.set_sibling_index(first, 1).has_value();
            const u32 before = panel.cache().rebuild_count();
            frames.frame();
            const u64 end = core::ticks_now();
            if (!moved) {
                context.fail("the first root could not move");
                return;
            }
            if (index < warmup) {
                continue;
            }
            samples.push_back(core::ticks_to_seconds(end - start) * 1000.0);
            rows.add(panel.rows_drawn());
            rebuilds.add(panel.cache().rebuild_count() - before);
        }
        context.add_phase("REBUILD", samples);
        if (!rows.within(1, HIERARCHY_ROW_LIMIT)) {
            context.fail(std::format(
              "the REBUILD frames drew {} to {} tree rows (each must draw 1 to {}, what the column holds)",
              rows.fewest,
              rows.most,
              HIERARCHY_ROW_LIMIT
            ));
            return;
        }
        if (!rebuilds.within(1, 1)) {
            context.fail(std::format(
              "the REBUILD frames rebuilt the tree {} to {} times (each should rebuild it once)",
              rebuilds.fewest,
              rebuilds.most
            ));
        }
    }

    /// <summary>
    /// The Hierarchy alone over 'entityCount' roots, the middle one selected and scrolled to: the row is its steady
    /// frame. With 'withRebuildPhase', the REBUILD phase follows the measured loop (rebuild_phase).
    /// </summary>
    void hierarchy_scenario(bench_context &context, u32 entityCount, bool withRebuildPhase) {
        editor_fixture fixture = {};
        if (!spawn_roots(fixture, entityCount)) {
            context.fail(fixture.problem());
            return;
        }
        editor::ui::hierarchy_panel panel = {};
        panel_frames frames(fixture, panel, HIERARCHY_ORIGIN, HIERARCHY_COLUMN);
        if (!frames.prepare()) {
            context.fail(fixture.problem());
            return;
        }
        const usize rowCount = panel.cache().rows().size();
        if (rowCount != entityCount) {
            context.fail(std::format("the tree lists {} rows for {} entities", rowCount, entityCount));
            return;
        }
        // The selection was revealed: the view sits in the middle of the rows, the clipper's whole range ahead of it
        // and behind it.
        const std::string middleRow = std::format("Cell_{}", entityCount / 2);
        if (!frames.recorded(editor::kit::widget_kind::TREE_ROW, middleRow)) {
            context.fail(std::format("the tree did not scroll to the selected row '{}'", middleRow));
            return;
        }

        count_range rows = {};
        count_range rebuilds = {};
        context.set_items(entityCount);
        context.measure([&]() {
            const u32 before = panel.cache().rebuild_count();
            frames.frame();
            if (context.is_timing()) {
                rows.add(panel.rows_drawn());
                rebuilds.add(panel.cache().rebuild_count() - before);
            }
        });
        if (!rows.within(1, HIERARCHY_ROW_LIMIT)) {
            context.fail(std::format(
              "the measured frames drew {} to {} tree rows (each must draw 1 to {}, what the column holds)",
              rows.fewest,
              rows.most,
              HIERARCHY_ROW_LIMIT
            ));
            return;
        }
        // A steady frame rebuilds nothing.
        if (!rebuilds.within(0, 0)) {
            context.fail(std::format(
              "the measured frames rebuilt the tree {} to {} times (a steady frame should not rebuild it)",
              rebuilds.fewest,
              rebuilds.most
            ));
            return;
        }
        if (withRebuildPhase) {
            rebuild_phase(context, fixture.context().scene(), panel, frames);
        }
    }

    /// <summary>
    /// The console alone over CONSOLE_LINE_COUNT lines of code text; 'scroll' moves its list by one view each frame,
    /// so every line a frame shows is shaped anew.
    /// </summary>
    void console_scenario(bench_context &context, bool scroll) {
        editor_fixture fixture = {};
        if (!fixture.ok()) {
            context.fail(fixture.problem());
            return;
        }
        editor::console_buffer &console = fixture.context().console();
        push_code_lines(console, CONSOLE_LINE_COUNT);
        editor::ui::console_panel panel = {};
        panel_frames frames(fixture, panel, CONSOLE_ORIGIN, CONSOLE_DOCK);
        if (!frames.prepare()) {
            context.fail(fixture.problem());
            return;
        }
        ImGuiWindow *lines = frames.view_window(editor::ui::console_panel::LINES_KEY);
        if (lines == nullptr || panel.lines_listed() < CONSOLE_LINE_COUNT) {
            context.fail(std::format("the console lists {} of {} lines", panel.lines_listed(), CONSOLE_LINE_COUNT));
            return;
        }
        // The premise of the rows: the code font is Fira Code's, its ligature pass runs.
        const editor::kit::typography &type = frames.typography();
        if (type.report().monoFile.empty() || type.report().ligatures != editor::kit::text::ligature_state::ACTIVE) {
            context.fail("the code font's ligatures are not active (Fira Code in bin/fonts, its calt read)");
            return;
        }

        // One view further down per frame, from the top (and back to it at the end): each frame shows lines no frame
        // before it showed, but the one its top edge cuts.
        f32 scrollY = 0.0f;
        count_range drawn = {};
        count_range shaped = {};
        if (scroll) {
            ImGui::SetScrollY(lines, scrollY);
            frames.frame();
        }
        context.set_items(CONSOLE_LINE_COUNT);
        context.measure([&]() {
            if (scroll) {
                scrollY = scrollY + lines->InnerRect.GetHeight() >= lines->ScrollMax.y ? 0.0f :
                  scrollY + lines->InnerRect.GetHeight();
                ImGui::SetScrollY(lines, scrollY);
            }
            const u64 missesBefore = type.runs().misses();
            frames.frame();
            if (context.is_timing()) {
                drawn.add(panel.lines_drawn());
                shaped.add(type.runs().misses() - missesBefore);
            }
        });
        if (!drawn.within(1, CONSOLE_ROW_LIMIT)) {
            context.fail(std::format(
              "the measured frames drew {} to {} log lines (each must draw 1 to {}, what the dock holds)",
              drawn.fewest,
              drawn.most,
              CONSOLE_ROW_LIMIT
            ));
            return;
        }
        // Scrolled, every measured frame shapes lines new to the cache; steady, none.
        const bool premise = scroll ? shaped.within(1, ~u64{0}) : shaped.within(0, 0);
        if (!premise) {
            context.fail(std::format(
              "the measured frames shaped {} to {} new runs ({})",
              shaped.fewest,
              shaped.most,
              scroll ? "each scrolled frame must shape some" : "a steady frame must shape none"
            ));
        }
    }
}

CONJURE_BENCHMARK(editor.default_layout_frame) {
#if !defined(CONJURE_WITH_SCRIPTING) || !CONJURE_WITH_SCRIPTING
    // One of the four pins is a script field. Omitting it would measure a different frame.
    context.skip("Grid Sweeper requires the scripting module (CONJURE_WITH_SCRIPTING=OFF)");
    return;
#endif
    editor_fixture fixture = {};
    if (!build_grid_sweeper_moment(fixture)) {
        context.fail(fixture.problem());
        return;
    }
    layout_frames frames(fixture);
    if (!frames.attach()) {
        context.fail(fixture.problem());
        return;
    }

    count_range vertices = {};
    context.measure([&]() {
        frames.frame();
        if (context.is_timing()) {
            vertices.add(frames.vertices());
        }
    });
    context.set_items(vertices.most);
    if (!vertices.within(1, DEFAULT_LAYOUT_VERTEX_LIMIT)) {
        context.fail(std::format(
          "the measured frames drew {} to {} vertices (each must draw some, the gate is {}, 1.3 times {})",
          vertices.fewest,
          vertices.most,
          DEFAULT_LAYOUT_VERTEX_LIMIT,
          DEFAULT_LAYOUT_VERTICES
        ));
    }
}

CONJURE_BENCHMARK(editor.scene_reach_flat_10k) {
    scene_reach_scenario(context, false);
}

CONJURE_BENCHMARK(editor.scene_reach_deep_10k) {
    scene_reach_scenario(context, true);
}

CONJURE_BENCHMARK(editor.hierarchy_frame_10k) {
    hierarchy_scenario(context, 10000, false);
}

CONJURE_BENCHMARK(editor.hierarchy_frame_100k) {
    hierarchy_scenario(context, 100000, true);
}

CONJURE_BENCHMARK(editor.console_frame) {
    console_scenario(context, false);
}

CONJURE_BENCHMARK(editor.console_scroll_ligatures) {
    console_scenario(context, true);
}
