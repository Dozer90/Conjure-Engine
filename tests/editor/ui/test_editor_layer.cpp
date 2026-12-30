#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/text/bundled_font_support.h"
#include "ui/module_test_support.h"

#include "editor/core/opening.h"
#include "editor/core/project_rename.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/text/baked_characters.h"
#include "editor/kit/typography.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/start_screen.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/imgui_layer.h"
#include "conjure/engine/layer.h"
#include "conjure/engine/layer_stack.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor_layer.h: the engine layer that owns the workspace and is the context's UI host while attached.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    void draw_frame(editor_test::headless_editor &editor, editor_layer &layer, imgui_frame_scope &scope) {
        scope.begin_frame();
        layer.on_update(editor.context().engine_context());
        layer.on_imgui(editor.context().engine_context());
        scope.end_frame();
        layer.on_frame_end(editor.context().engine_context());
    }

    [[nodiscard]] bool same_colour(const ImVec4 &left, const ImVec4 &right) noexcept {
        return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
    }

    /// <summary>
    /// A theme colour as ImGui's style holds it.
    /// </summary>
    [[nodiscard]] ImVec4 style_colour(const theme_colour &colour) noexcept {
        return ImVec4(
          static_cast<f32>(colour.r) / 255.0f,
          static_cast<f32>(colour.g) / 255.0f,
          static_cast<f32>(colour.b) / 255.0f,
          static_cast<f32>(colour.a) / 255.0f
        );
    }

    [[nodiscard]] ImVec4 panel_colour(std::string_view themeName) {
        const theme *value = find_builtin_theme(themeName);
        REQUIRE(value != nullptr);
        return style_colour(value->colours.panel);
    }

    /// <summary>
    /// The stock items the module consumer last noted for a module panel; nullopt when no loaded module has it.
    /// </summary>
    [[nodiscard]] std::optional<u32> noted_stock_items(editor_test::headless_editor &editor, std::string_view name) {
        for (const module_panel_entry &entry : editor.context().module_consumer().panels()) {
            if (entry.name == name) {
                return entry.stockItems;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// True when a WARN logged so far says the module icon of that name was left out.
    /// </summary>
    [[nodiscard]] bool icon_left_out(editor_test::headless_editor &editor, std::string_view name) {
        const std::string text = "icon '" + std::string(name) + "' left out";
        return editor.log().contains(core::log_level::WARN, text);
    }

    /// <summary>
    /// Writes a user theme file into the editor's themes folder; returns the file.
    /// </summary>
    std::filesystem::path write_user_theme(editor_test::headless_editor &editor, const theme &value) {
        const std::filesystem::path folder = editor.user_config_directory() / THEME_FOLDER_NAME;
        core::vfs::native_file_system files(folder);
        CONJURE_REQUIRE_OK(files.write_text_file("on-disk.conjure-theme.json", serialise_theme(value)));
        return folder / "on-disk.conjure-theme.json";
    }

    [[nodiscard]] std::filesystem::path layout_path(const editor_test::headless_editor &editor) {
        return editor.project_directory() / ".conjure" / "editor_layout.ini";
    }

    /// <summary>
    /// A UI host of another layer, to check that a layer only ever unregisters itself.
    /// </summary>
    class other_host final : public editor_ui_host {
        public:
            other_host() = default;
            ~other_host() override = default;

        public:
            void request_layout_reset() override {}
            void request_theme_refresh() override {}
    };

    /// <summary>
    /// Runs whole editor frames: the engine's own frame, then a pending project restart (pump_frame).
    /// </summary>
    void pump_frames(editor_application &application, u32 frames) {
        for (u32 frame = 0; frame < frames; ++frame) {
            CONJURE_REQUIRE_OK(application.pump_frame());
        }
    }

    /// <summary>
    /// The first layer of type T in the layer stack of the engine that runs now. Never kept across a project open,
    /// which frees that stack; nullptr until the boot's first frame attached a layer pushed after initialise().
    /// </summary>
    template<typename T>
    [[nodiscard]] T *live_layer(editor_application &application) {
        for (const std::unique_ptr<engine::layer> &layer : application.engine().layers().layers()) {
            if (T *found = dynamic_cast<T *>(layer.get()); found != nullptr) {
                return found;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// File > New project through the workspace of the layer that runs now: creates <parent>/<name>, pumps the frame
    /// whose end restarts the engine over it, then the frames in which the new UI layer attaches and lays out.
    /// </summary>
    void create_and_open(editor_application &application, const std::filesystem::path &parent, std::string_view name) {
        editor_layer *ui = live_layer<editor_layer>(application);
        REQUIRE(ui != nullptr);
        REQUIRE(ui->workspace() != nullptr);
        CONJURE_REQUIRE_OK(
          ui->workspace()->request_create_project(application.context(), parent.generic_string(), name)
        );
        REQUIRE(application.has_pending_project_open());
        pump_frames(application, 1);
        REQUIRE_FALSE(application.has_pending_project_open());
        REQUIRE(application.context().has_project());
        CHECK(std::filesystem::equivalent(application.context().project()->root_directory(), parent / name));
        pump_frames(application, 8);
    }

    /// <summary>
    /// Starts the windowed editor over an engine without a window, a GPU or audio, until its UI layer is there.
    /// </summary>
    void start_windowed(editor_application &application, editor_options options) {
        options.headless = false;
        options.engineArguments.emplace_back("--headless");
        CONJURE_REQUIRE_OK(application.initialise(options, [](editor_context &context) {
            return create_editor_layer(context);
        }));
        pump_frames(application, 2);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Hold the lookup of the model using the selected image. Only the background reader waits. The
    // test restores the project's mount table in the context before it requests the next project.
    struct held_model final : core::vfs::file_system {
        core::vfs::file_system *files = nullptr;
        std::binary_semaphore resume{0};
        std::atomic<bool> claimed = false;
        std::atomic<bool> waiting = false;
        std::atomic<bool> exited = false;
        bool heldAtDetach = false;
        bool joinedBeforeShutdown = false;

        core::result<core::vfs::file_stat> stat(std::string_view path) override {
            if (path == "assets://tree.gltf" && !core::jobs::is_main_thread() && !claimed.exchange(true)) {
                auto file = files->open_read(path);
                if (file.has_value()) {
                    struct exit_signal {
                        std::atomic<bool> &done;
                        ~exit_signal() { done.store(true); }
                    };
                    // A returned file call alone would not prove that the worker has finished.
                    thread_local const exit_signal onExit{exited};
                    (void) onExit;
                    waiting.store(true);
                    resume.acquire();
                }
            }
            return files->stat(path);
        }

        core::result<void> enumerate(
          std::string_view directory,
          core::vfs::enumerate_flags flags,
          const core::vfs::enumerate_callback &callback
        ) override {
            return files->enumerate(directory, flags, callback);
        }

        core::result<std::vector<std::byte>> read_file(std::string_view path) override {
            return files->read_file(path);
        }

        core::result<void> write_file(std::string_view path, std::span<const std::byte> data) override {
            return files->write_file(path, data);
        }

        core::result<void> write_file_atomic(std::string_view path, std::span<const std::byte> data) override {
            return files->write_file_atomic(path, data);
        }

        core::result<void> rename(std::string_view from, std::string_view to) override {
            return files->rename(from, to);
        }

        core::result<void> remove(std::string_view path) override {
            return files->remove(path);
        }

        core::result<void> create_directories(std::string_view path) override {
            return files->create_directories(path);
        }

        core::result<std::unique_ptr<core::vfs::file>> open_read(std::string_view path) override {
            return files->open_read(path);
        }
    };

    // Reverse detach order brackets the real editor layer with these two observations.
    struct lookup_witness final : engine::layer {
        held_model &model;
        editor_layer *ui = nullptr;

        explicit lookup_witness(held_model &file, editor_layer *panel = nullptr) :
            layer("lookup witness"),
            model(file),
            ui(panel) {}

        void on_detach(engine::engine_context &context) override {
            if (!ui) {
                model.heldAtDetach = model.waiting.load() && !model.exited.load();
                model.resume.release();
                return;
            }
            model.joinedBeforeShutdown = ui->workspace() == nullptr && model.exited.load() &&
              context.assetDatabase && context.assetDatabase->find_by_path("assets://tree.gltf").has_value();
        }
    };
#endif

    // Keep the last activity after close so a missed stage or an early reveal is visible to the test.
    struct layer_startup_window final : startup_window {
        std::shared_ptr<engine::startup_activity> activity = {};
        std::shared_ptr<core::callback_log_sink> observer = {};
        std::shared_ptr<std::atomic<bool>> sawScan = {};
        std::string beforeWindow = {};
        std::string afterPlacement = {};
        int opened = 0;
        int closed = 0;
        bool hadPrevious = false;

        void open(std::shared_ptr<engine::startup_activity> current, const platform::window *previous) override {
            ++opened;
            activity = std::move(current);
            hadPrevious = previous != nullptr;
            beforeWindow.clear();
            afterPlacement.clear();
            // scan() logs its report synchronously just before returning. Observe the actual flag there,
            // even when the entire scan runs inside initialise() without a single frame.
            sawScan = std::make_shared<std::atomic<bool>>(false);
            observer = std::make_shared<core::callback_log_sink>(
              [seen = sawScan, state = activity](const core::log_message &message) {
                  if (message.text.starts_with("scanned ") && state->scanning.load()) {
                      seen->store(true);
                  }
              }
            );
            core::log::add_sink(observer);
        }

        void follow(std::string_view project, const platform::window *window) override {
            if (window == nullptr) {
                beforeWindow = project;
            } else {
                afterPlacement = project;
            }
        }

        void close() override {
            core::log::remove_sink(observer);
            ++closed;
        }
    };

    // Show the card with normal launch options, but initialise the windowed editor over null devices.
    std::shared_ptr<layer_startup_window> start_covered(
      editor_application &application, editor_options options, bool render = false
    ) {
        auto card = std::make_shared<layer_startup_window>();
        application.show_startup({}, card);
        options.headless = false;
        options.compileScripts = false;
        options.engineArguments = {"--headless", "--log-level", "info"};
        if (!render) {
            options.engineArguments.emplace_back("--no-render");
        }
        CONJURE_REQUIRE_OK(application.initialise(options, [](editor_context &context) {
            return create_editor_layer(context);
        }));
        REQUIRE(card->activity);
        CHECK(card->opened == 1);
        CHECK(card->closed == 0);
        CHECK_FALSE(card->hadPrevious);
        CHECK_FALSE(card->activity->drawn);
        auto &window = CONJURE_REQUIRE_NOT_NULL(application.engine().context().window);
        REQUIRE(window.as_null() != nullptr);
        CHECK_FALSE(window.is_visible());
        return card;
    }

    /// <summary>
    /// Writes a project whose file still has the old name, as an earlier editor left it; returns that file.
    /// </summary>
    std::filesystem::path write_old_project(const std::filesystem::path &root) {
        editor_test::write_file_with_folders(root / "project.json", R"({"name":"Older Game"})");
        return root / "project.json";
    }

    /// <summary>
    /// Trusts an old project and requests its rename, as the window does once the person agreed.
    /// </summary>
    void request_rename(editor_application &application, const std::filesystem::path &file) {
        CONJURE_REQUIRE_OK(application.trust().trust(file.parent_path(), false, "test"));
        const auto found = project_rename::inspect(file);
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        CONJURE_REQUIRE_OK(application.request_project_rename(found.value()));
        REQUIRE(application.has_pending_project_open());
    }

    /// <summary>
    /// True when a file of that name is anywhere under the folder.
    /// </summary>
    [[nodiscard]] bool holds_file_named(const std::filesystem::path &folder, std::string_view name) {
        std::error_code error = {};
        std::filesystem::recursive_directory_iterator entry(folder, error);
        for (; !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
            if (entry->path().filename() == std::filesystem::path(name)) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The windowed editor on the null platform with a scene of a new project and the Game panel in front: the events
    /// go in through the window and take the engine's own way through ImGui's layer, the panels and the input state.
    /// </summary>
    class played_editor {
        private:
            testing::log_capture mLogs = {};
            testing::temp_directory mUserConfig = {};
            testing::temp_directory mParent = {};

        public:
            editor_application application = {};
            editor_layer *ui = nullptr;
            platform::null_backend *window = nullptr;

        public:
            explicit played_editor(std::string_view project) {
                editor_options options = editor_test::scratch_editor_options(mUserConfig.path());
                options.headless = false;
                options.noScripting = true;
                options.engineArguments.emplace_back("--headless");
                CONJURE_REQUIRE_OK(application.initialise(options, [](editor_context &owner) {
                    return create_editor_layer(owner);
                }));
                pump_frames(application, 2);
                create_and_open(application, mParent.path(), project);
                // A new project has no scene, and Play needs one.
                command_request scene = {};
                scene.name = "scene.new";
                scene.args = core::json::object({{"name", std::string(project)}});
                CONJURE_REQUIRE_OK(context().dispatcher().execute(scene));
                ui = live_layer<editor_layer>(application);
                REQUIRE(ui != nullptr);
                REQUIRE(context().has_scene());
                REQUIRE(ui->workspace()->show_panel("game"));
                pump_frames(application, 4);
                window = context().engine_context().window->as_null();
                REQUIRE(window != nullptr);
            }

        public:
            [[nodiscard]] editor_context &context() {
                return application.context();
            }

            /// <summary>
            /// What the game reads: the engine's input state.
            /// </summary>
            [[nodiscard]] const platform::input &input() {
                return *context().engine_context().input;
            }

            [[nodiscard]] math::vec2 centre_of(std::string_view panel) const {
                const ImGuiWindow *found = ImGui::FindWindowByName(editor_panel::window_name_for("", panel).c_str());
                REQUIRE(found != nullptr);
                const ImVec2 centre = found->Rect().GetCenter();
                return math::vec2(centre.x, centre.y);
            }

            [[nodiscard]] bool focused(std::string_view panel) const {
                const ImGuiWindow *found = ImGui::FindWindowByName(editor_panel::window_name_for("", panel).c_str());
                const ImGuiWindow *now = ImGui::GetCurrentContext()->NavWindow;
                return found != nullptr && now != nullptr && now->RootWindow == found;
            }

            void move(const math::vec2 &position) {
                window->push_event(platform::mouse_move_event{.position = position});
                pump_frames(application, 3);
            }

            /// <summary>
            /// A click; true when the engine's input, the game's, got its press.
            /// </summary>
            bool click() {
                platform::mouse_button_event button = {};
                button.button = platform::mouse_button::LEFT;
                button.action = platform::button_action::PRESS;
                window->push_event(button);
                pump_frames(application, 1);
                const bool pressed = input().snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT);
                pump_frames(application, 2);
                button.action = platform::button_action::RELEASE;
                window->push_event(button);
                pump_frames(application, 3);
                return pressed;
            }

            /// <summary>
            /// Presses and releases a key; true when the engine's input, the game's, got its press.
            /// </summary>
            bool press(
              platform::key code,
              platform::key_modifier_flags modifiers = platform::key_modifier_flags::NONE
            ) {
                platform::key_event key = {};
                key.keyCode = code;
                key.modifiers = modifiers;
                key.action = platform::button_action::PRESS;
                window->push_event(key);
                pump_frames(application, 1);
                const bool pressed = input().snapshot().is_key_pressed(code);
                pump_frames(application, 1);
                key.action = platform::button_action::RELEASE;
                window->push_event(key);
                pump_frames(application, 3);
                return pressed;
            }
    };
}

TEST_SUITE("editor/ui/editor_layer") {

    TEST_CASE("editor_layer - drawing the start screen hands the hidden window to the user") {
        testing::log_capture logs = {};
        const testing::temp_directory config = {};
        editor_application application = {};
        const auto card = start_covered(application, editor_test::scratch_editor_options(config.path()));
        pump_frames(application, 3);
        REQUIRE(live_layer<editor_layer>(application) != nullptr);
        CHECK(card->activity->drawn);
        CHECK(card->closed == 1);
        CHECK(application.engine().context().window->is_visible());
        CHECK_FALSE(logs.contains(core::log_level::WARN, "while it was hidden"));
        application.shutdown();
        CHECK(card->closed == 1);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("editor_layer - a hidden window without a swapchain opens after one retry and explains why") {
        testing::log_capture logs = {};
        const testing::temp_directory config = {};
        editor_application application = {};
        const auto card = start_covered(application, editor_test::scratch_editor_options(config.path()), true);
        REQUIRE(application.engine().context().renderer != nullptr);
        for (int frame = 0; frame < 3 && !card->activity->drawn; ++frame) {
            pump_frames(application, 1);
        }
        REQUIRE(card->activity->drawn);
        CHECK(card->closed == 0);
        CHECK_FALSE(application.engine().context().window->is_visible());
        pump_frames(application, 1);
        CHECK(card->closed == 1);
        CHECK(application.engine().context().window->is_visible());
        CHECK_FALSE(card->activity->failed.load());
        CHECK(logs.contains(
          core::log_level::WARN, "Couldn't draw into the editor's window while it was hidden, so it opens now."
        ));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "startup card"));
        application.shutdown();
    }
#endif

    TEST_CASE("editor_layer - a switch follows the project before scanning and after placement even on fallback") {
        testing::log_capture logs = {};
        const testing::temp_directory config = {};
        const testing::temp_directory parent = {};
        const auto original = parent.path() / "Original";
        const auto next = parent.path() / "Next";
        editor_test::write_project(original, "Orchard");
        std::string_view expected = "Garden";
        SUBCASE("open the next project") {
            editor_test::write_project(next, "Garden");
        }
        SUBCASE("the next engine fails so the old project opens again") {
            logs.allow_errors();
            editor_test::write_project(next, "Broken", R"("time": {"max_frame_delta_seconds": 0.001})");
            expected = "Orchard";
        }
        auto options = editor_test::scratch_editor_options(config.path());
        options.projectPath = original;
        options.trustProject = true;
        editor_application application = {};
        const auto card = start_covered(application, options);
        CHECK(card->beforeWindow == "Orchard");
        CHECK(card->afterPlacement == "Orchard");
        CHECK(card->sawScan->load());
        CHECK_FALSE(card->activity->scanning.load());
        pump_frames(application, 3);
        REQUIRE(card->closed == 1);
        REQUIRE(application.engine().context().window->is_visible());
        const auto previous = card->activity;
        CONJURE_REQUIRE_OK(application.trust().trust(next, false, "test"));
        CONJURE_REQUIRE_OK(application.request_open_project(next));
        pump_frames(application, 1);
        REQUIRE(card->opened == 2);
        CHECK(card->hadPrevious);
        CHECK(card->closed == 1);
        REQUIRE(card->activity != previous);
        CHECK_FALSE(card->activity->drawn);
        CHECK_FALSE(application.engine().context().window->is_visible());
        CHECK(card->beforeWindow == expected);
        CHECK(card->afterPlacement == expected);
        CHECK(card->sawScan->load());
        CHECK_FALSE(card->activity->scanning.load());
        CHECK(CONJURE_REQUIRE_NOT_NULL(application.context().project()).game_name() == expected);
        CHECK(application.startup_problem().empty() == (expected == "Garden"));
        pump_frames(application, 3);
        CHECK(card->activity->drawn);
        CHECK(card->closed == 2);
        CHECK(application.engine().context().window->is_visible());
        application.shutdown();
    }

    TEST_CASE("editor_layer - quitting or shutting down before the first picture closes the card once") {
        testing::log_capture logs = {};
        const testing::temp_directory config = {};
        editor_application application = {};
        const auto card = start_covered(application, editor_test::scratch_editor_options(config.path()));
        SUBCASE("quit during opening") {
            application.request_quit(0);
            pump_frames(application, 1);
            CHECK(card->closed == 1);
            CHECK_FALSE(application.engine().context().window->is_visible());
        }
        SUBCASE("shutdown without a frame") {}
        application.shutdown();
        CHECK(card->closed == 1);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("editor_layer - a script build during opening marks the card until the tool exits") {
        testing::log_capture logs = {};
        const testing::temp_directory config = {};
        const testing::temp_directory project = {};
        const testing::temp_directory tools = {};
        editor_test::write_project(project.path(), "Orchard");
        auto options = editor_test::scratch_editor_options(config.path());
        options.projectPath = project.path();
        options.trustProject = true;
        editor_application application = {};
        const auto card = start_covered(application, options);
        // The replay child runs in the project. Hold it inside the real runner across the first UI frame.
        const auto fake = testing::replaying_copy(
          tools, std::filesystem::path(CONJURE_EDITOR_TEST_PROCESS_CHILD), "fake_dotnet",
          "when build lock-hold compile.lock compiling.ready release.build\necho 10.0.100\n"
        );
        CONJURE_REQUIRE_OK(fake);
        const auto path = fake.value().u8string();
        auto &context = application.context();
        context.set_dotnet_executable(std::string(path.begin(), path.end()));
        command_request script = {};
        script.name = "script.create";
        script.args = core::json::object({{"name", "Tree"}});
        CONJURE_REQUIRE_OK(context.dispatcher().execute(script));
        CHECK_FALSE(card->activity->compiling.load());
        protocol_request request = {};
        request.command = "script.compile";
        REQUIRE_FALSE(context.dispatcher().dispatch(request).has_value());
        REQUIRE(context.script_compile_pending());
        REQUIRE(editor_test::step_until([] {}, [&]() {
            return std::filesystem::exists(project.path() / "compiling.ready");
        }));
        CHECK(card->activity->compiling.load());
        CHECK(card->activity->stage() == engine::startup_stage::COMPILING);
        pump_frames(application, 3);
        CHECK(card->closed == 1);
        CHECK(application.engine().context().window->is_visible());
        CHECK(card->activity->compiling.load());
        editor_test::write_file_with_folders(project.path() / "release.build", "done");
        REQUIRE(editor_test::step_until([] {}, [&]() { return !card->activity->compiling.load(); }));
        application.shutdown();
    }
#endif

    TEST_CASE("editor_layer - attaches a workspace over the project's layout file and detaches it") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        CHECK(layer.name() == "editor-ui");
        CHECK(layer.workspace() == nullptr);
        CHECK(editor.context().ui_host() == nullptr);
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE(layer.workspace() != nullptr);
        usize defaults = 0;
        for (const panel_descriptor &descriptor : layer.workspace()->panels().descriptors()) {
            defaults += descriptor.openByDefault ? 1 : 0;
        }
        CHECK(layer.workspace()->open_panel_count() == defaults);
        CHECK(layer.workspace()->layout_file() == LAYOUT_FILE);
        CHECK(editor.context().ui_host() == &layer);
        layer.on_detach(editor.context().engine_context());
        CHECK(layer.workspace() == nullptr);
        CHECK(editor.context().ui_host() == nullptr);
        // Without an ImGui context there was no layout to save.
        CHECK_FALSE(std::filesystem::exists(layout_path(editor)));
    }

    TEST_CASE("editor_layer - the kit keeps dragged widths in the user settings file only when the context keeps "
              "them (#352)") {
        editor_test::headless_editor editor = {};
        CHECK_FALSE(static_cast<bool>(editor_layer(editor.context()).kit().widths().remember));
        editor.context().set_keeps_column_widths(true);
        const editor_layer layer(editor.context());
        const kit::width_store &store = layer.kit().widths();
        REQUIRE(static_cast<bool>(store.remember));
        store.remember("inspector:Transform", 130.0f);
        CHECK(store.find("inspector:Transform") == std::optional<f32>(130.0f));
        // The file is the user's, not the project's: the next start reads it whatever project it opens.
        const std::filesystem::path &config = editor.context().user_config_directory();
        CHECK(load_user_settings(config).settings.columnWidths.at("inspector:Transform") == 130.0f);
        store.remember("inspector:Transform", std::nullopt);
        CHECK(load_user_settings(config).settings.columnWidths.empty());
        // A folder where the file belongs: no write can succeed, and the session hears of it once.
        std::filesystem::remove(config / USER_SETTINGS_FILE_NAME);
        std::filesystem::create_directories(config / USER_SETTINGS_FILE_NAME / "full");
        editor.log().clear();
        store.remember("inspector:Transform", 150.0f);
        store.remember("table:assets/Type", 160.0f);
        CHECK(editor.log().messages(core::log_level::WARN).size() == 1);
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save column widths for 'inspector:Transform'. "));
        CHECK(editor.log().contains(core::log_level::WARN, "This warning appears once."));
    }

    TEST_CASE("editor_layer - attaching gives the window the editor icon") {
        editor_test::headless_editor editor = {};
        platform::window *window = editor.context().engine_context().window;
        REQUIRE(window != nullptr);
        REQUIRE(window->as_null() != nullptr);
        CONJURE_REQUIRE_OK(window->set_icon({}));
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE_FALSE(window->as_null()->icons().empty());
        CHECK(window->as_null()->icons().front().width() == 16);
        CHECK(window->as_null()->icons().back().width() == 256);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - a scripted session's path fields get no picker, a null window's says why until detach") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        CHECK_FALSE(editor.context().system_dialogs_enabled());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        CHECK(layer.kit().picker().pick == nullptr);
        CHECK(layer.kit().picker().unavailable.empty());
        layer.on_detach(editor.context().engine_context());
        // As if a person ran it (#316): the null window has no picker and says so; detaching drops the hook.
        editor.context().set_system_dialogs_enabled(true);
        editor_layer second(editor.context());
        CONJURE_REQUIRE_OK(second.on_attach(editor.context().engine_context()));
        CHECK(second.kit().picker().pick == nullptr);
        CHECK(second.kit().picker().unavailable.find("type the path") != std::string::npos);
        second.on_detach(editor.context().engine_context());
        CHECK(second.kit().picker().unavailable.empty());
    }

    TEST_CASE("editor_layer - #422 files are handed to the desktop for a person only, until detach") {
        editor_test::headless_editor editor = {};
        editor_layer scripted(editor.context());
        CONJURE_REQUIRE_OK(scripted.on_attach(editor.context().engine_context()));
        CHECK_FALSE(static_cast<bool>(editor.context().file_opener()));
        scripted.on_detach(editor.context().engine_context());
        // As if a person ran it: the null window has no desktop, and says so.
        editor.context().set_system_dialogs_enabled(true);
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE(static_cast<bool>(editor.context().file_opener()));
        const core::result<void> opened =
          editor.context().file_opener()(editor.project_directory() / "project.cnjr", false);
        REQUIRE_FALSE(opened.has_value());
        CHECK(opened.get_error().is(platform::platform_error::FEATURE_UNAVAILABLE));
        layer.on_detach(editor.context().engine_context());
        CHECK_FALSE(static_cast<bool>(editor.context().file_opener()));
    }

    TEST_CASE("editor_layer - on_update refreshes and on_imgui draws only inside an ImGui frame") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Visible");
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        layer.on_update(editor.context().engine_context());
        layer.on_imgui(editor.context().engine_context());
        CHECK(layer.frames_drawn() == 0);
        imgui_frame_scope scope{};
        draw_frame(editor, layer, scope);
        CHECK(layer.frames_drawn() == 1);
        platform::key_event key = {};
        key.keyCode = platform::key::A;
        key.action = platform::button_action::PRESS;
        CHECK_FALSE(layer.on_event(editor.context().engine_context(), platform::event(key)));
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - files dropped on the window reach the Assets panel through the workspace") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        // Opening a project restarts the engine (editor_context::rebind): its context and window are new, so each step
        // reads them again instead of keeping the start screen's, which the restart frees.
        const auto live_context = [&]() -> engine::engine_context & {
            return editor.context().engine_context();
        };
        REQUIRE(live_context().window->as_null() != nullptr);
        const testing::temp_directory outside("drop");
        const std::u8string text = editor_test::write_tiny_png(outside.path() / "dropped here.png").u8string();
        const std::array<std::string, 1> paths = {std::string(text.begin(), text.end())};
        const testing::temp_directory parent = {};
        const std::filesystem::path copy = parent.path() / "Dropped" / "assets" / "dropped here.png";
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(live_context()));
        const auto drop = [&] {
            engine::engine_context &engineContext = live_context();
            platform::null_backend *window = engineContext.window->as_null();
            REQUIRE(window != nullptr);
            window->simulate_drop_files(paths);
            for (const platform::event &event : window->pump_events()) {
                CHECK_FALSE(layer.on_event(engineContext, event));
            }
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
        };
        const auto open_project_and_point_at_assets = [&] {
            const std::string folder = parent.path().generic_string();
            CONJURE_REQUIRE_OK(layer.workspace()->request_create_project(editor.context(), folder, "Dropped"));
            editor.pump();
            for (int frame = 0; frame < 4; ++frame) {
                draw_frame(editor, layer, scope);
            }
            const ImGuiWindow *assets = ImGui::FindWindowByName(editor_panel::window_name_for("", "assets").c_str());
            REQUIRE(assets != nullptr);
            scope.set_mouse(math::vec2(assets->Rect().GetCenter().x, assets->Rect().GetCenter().y), false);
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
        };
        SUBCASE("dropped on the Assets panel: imported") {
            open_project_and_point_at_assets();
            drop();
            CHECK(std::filesystem::is_regular_file(copy));
        }
        SUBCASE("dropped on the start screen: let go, not imported into the project opened next") {
            draw_frame(editor, layer, scope);
            drop();
            open_project_and_point_at_assets();
            CHECK_FALSE(std::filesystem::exists(copy));
        }
        layer.on_detach(live_context());
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("editor_layer - switching projects joins a held Used By lookup before the old database closes") {
        const testing::temp_directory config = {};
        const testing::temp_directory parent = {};
        held_model model;
        editor_application application = {};
        auto options = editor_test::scratch_editor_options(config.path());
        options.headless = false;
        options.engineArguments.emplace_back("--headless");
        CONJURE_REQUIRE_OK(application.initialise(options, [&](editor_context &context) {
            auto ui = std::make_unique<editor_layer>(context);
            if (context.has_project() && !model.files) {
                context.engine().layers().push_layer(std::make_unique<lookup_witness>(model, ui.get()));
            }
            return ui;
        }));
        pump_frames(application, 2);
        create_and_open(application, parent.path(), "ProjectA");
        auto &context = application.context();
        const auto assets = context.project()->assets_directory();
        (void) editor_test::write_tiny_png(assets / "leaf.png");
        editor_test::write_file_with_folders(assets / "tree.gltf",
          R"({"asset":{"version":"2.0"},"images":[{"uri":"leaf.png"}],"textures":[{"source":0}]})");
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto leaf = database.add_file("assets://leaf.png");
        const auto tree = database.add_file("assets://tree.gltf");
        CONJURE_REQUIRE_OK(leaf);
        CONJURE_REQUIRE_OK(tree);
        const std::array ids = {leaf.value(), tree.value()};
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(context.engine_context().jobs);
        CONJURE_REQUIRE_OK(database.import(ids, jobs));
        REQUIRE(database.owners_of_side_file("assets://leaf.png") == std::vector{tree.value()});
        application.engine().layers().push_overlay(std::make_unique<lookup_witness>(model));
        pump_frames(application, 2);
        auto &ui = CONJURE_REQUIRE_NOT_NULL(live_layer<editor_layer>(application));
        auto &workspace = CONJURE_REQUIRE_NOT_NULL(ui.workspace());
        constexpr auto PANEL = asset_properties_panel::REGISTRY_NAME;
        REQUIRE(workspace.show_panel(PANEL));
        auto &panel = CONJURE_REQUIRE_NOT_NULL(dynamic_cast<asset_properties_panel *>(workspace.find_panel(PANEL)));
        model.files = &context.filesystem();
        context.engine_context().filesystem = &model;
        panel.show(leaf.value(), true);
        const bool entered = editor_test::step_until([&] { pump_frames(application, 1); }, [&] {
            return model.waiting.load();
        });
        context.engine_context().filesystem = model.files;
        REQUIRE(entered);
        create_and_open(application, parent.path(), "ProjectB");
        CHECK(model.heldAtDetach);
        CHECK(model.joinedBeforeShutdown);
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(application.context().asset_database()).find_by_path(
          "assets://tree.gltf"
        ).has_value());
        application.shutdown();
    }
#endif

    TEST_CASE("editor_layer - after two project opens a file dropped on the window reaches the Assets panel of the "
      "engine that runs now") {
        // The windowed editor's own path on the null platform: windowed options, so boot_engine pushes the engine's
        // imgui_layer and the UI layer of conjure_editor's factory for every boot, over an engine started with
        // --headless (null window, rhi and audio). Every project open restarts the engine; the drop goes in through
        // the window of the engine that runs after the second one, and that engine's frame routes it to its layers.
        testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory parent = {};
        const testing::temp_directory outside("drop");
        const std::u8string text = editor_test::write_tiny_png(outside.path() / "dropped here.png").u8string();
        const std::array<std::string, 1> paths = {std::string(text.begin(), text.end())};
        editor_options options = editor_test::scratch_editor_options(userConfig.path());
        options.headless = false;
        options.engineArguments.emplace_back("--headless");
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, [](editor_context &context) {
            return create_editor_layer(context);
        }));
        CHECK_FALSE(application.context().is_headless());
        pump_frames(application, 2);
        REQUIRE(live_layer<editor_layer>(application) != nullptr);
        REQUIRE_FALSE(application.context().has_project());

        create_and_open(application, parent.path(), "ProjectA");
        // Kept as a number only: boot_engine makes B's layer while A's engine still owns A's (the old application is
        // freed after the new one starts), so a different address is a different layer.
        const std::uintptr_t layerOfA = reinterpret_cast<std::uintptr_t>(live_layer<editor_layer>(application));
        create_and_open(application, parent.path(), "ProjectB");

        editor_layer *ui = live_layer<editor_layer>(application);
        REQUIRE(ui != nullptr);
        CHECK(reinterpret_cast<std::uintptr_t>(ui) != layerOfA);
        CHECK(application.context().ui_host() == ui);
        engine::imgui_layer *imgui = live_layer<engine::imgui_layer>(application);
        REQUIRE(imgui != nullptr);
        REQUIRE(ImGui::GetCurrentContext() == imgui->context());
        const ImGuiWindow *assets = ImGui::FindWindowByName(editor_panel::window_name_for("", "assets").c_str());
        REQUIRE(assets != nullptr);
        const ImVec2 centre = assets->Rect().GetCenter();
        const std::filesystem::path copy = parent.path() / "ProjectB" / "assets" / "dropped here.png";

        // Read after the second open: the restarts freed the start screen's window and A's.
        platform::null_backend *window = application.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        const auto drop_at = [&](math::vec2 pointer) {
            // GLFW's order: the pointer moves to the drop point, then the files arrive, in one pump.
            window->push_event(platform::event(platform::mouse_move_event{.position = pointer}));
            window->simulate_drop_files(paths);
            REQUIRE(window->pending_event_count() == 2);
            pump_frames(application, 1);
            CHECK(window->pending_event_count() == 0);
        };
        const u64 forwarded = imgui->stats().eventsForwarded;
        SUBCASE("dropped on the main menu bar: not imported") {
            drop_at(math::vec2(4.0f, 4.0f));
            pump_frames(application, 1);
            CHECK_FALSE(std::filesystem::exists(copy));
        }
        SUBCASE("dropped on the Assets panel: imported into the project open now") {
            drop_at(math::vec2(centre.x, centre.y));
            CHECK(std::filesystem::is_regular_file(copy));
        }
        // The pointer reached this boot's ImGui through the engine's own dispatch, and nothing reached A.
        CHECK(imgui->stats().eventsForwarded > forwarded);
        CHECK_FALSE(holds_file_named(parent.path() / "ProjectA", "dropped here.png"));
        application.shutdown();
    }

    TEST_CASE("regression - #471 a project that could not be renamed tells why, also with another project open") {
        testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory parent = {};
        editor_application application = {};
        start_windowed(application, editor_test::scratch_editor_options(userConfig.path()));
        bool other = false;
        bool revoked = false;       // else the file changes
        bool grouped = false;       // or neither, and a group of changes is still open
        SUBCASE("the file changed, on the start screen") {}
        SUBCASE("the project is no longer trusted, on the start screen") {
            revoked = true;
        }
        SUBCASE("the file changed, with another project open") {
            other = true;
        }
        SUBCASE("the project is no longer trusted, with another project open") {
            other = true;
            revoked = true;
        }
        SUBCASE("a group of changes began, on the start screen") {
            grouped = true;
        }
        SUBCASE("a group of changes began, with another project open") {
            other = true;
            grouped = true;
        }
        if (other) {
            create_and_open(application, parent.path(), "Stays");
        }
        const auto file = write_old_project(parent.path() / "Old");
        request_rename(application, file);
        REQUIRE_FALSE(kit::any_modal_open());
        if (revoked) {
            CONJURE_REQUIRE_OK(application.trust().revoke(file.parent_path()));
        } else if (grouped) {
            CONJURE_REQUIRE_OK(application.context().undo().begin_transaction("Group", 0));
        } else {
            editor_test::write_file_with_folders(file, R"({"name":"Another Name"})");
        }
        pump_frames(application, 1);
        CHECK_FALSE(application.has_pending_project_open());
        CHECK(application.context().has_project() == other);
        CHECK(std::filesystem::is_regular_file(file));
        CHECK_FALSE(application.startup_problem().empty());
        // Nobody asked through the start screen, which shows only its own attempts, so a message says it there too.
        pump_frames(application, 3);
        CHECK(kit::any_modal_open());
        application.shutdown();
    }

    TEST_CASE("regression - a project that does not start says why, also with another project open") {
        testing::log_capture logs = {};
        logs.allow_errors();
        const testing::temp_directory userConfig = {};
        const testing::temp_directory parent = {};
        editor_application application = {};
        start_windowed(application, editor_test::scratch_editor_options(userConfig.path()));
        bool other = false;
        bool renamed = false;
        SUBCASE("on the start screen") {}
        SUBCASE("with another project open") {
            other = true;
        }
        SUBCASE("an old project after its rename, on the start screen") {
            renamed = true;
        }
        SUBCASE("an old project after its rename, with another project open") {
            other = true;
            renamed = true;
        }
        if (other) {
            create_and_open(application, parent.path(), "Stays");
        }
        // The file can be read, but no engine starts with frames shorter than one of its fixed steps.
        constexpr std::string_view SHORT_FRAMES = R"("time": {"max_frame_delta_seconds": 0.001})";
        const auto folder = parent.path() / "Broken";
        if (renamed) {
            const auto file = folder / "project.json";
            editor_test::write_file_with_folders(file, std::format(R"({{"name": "Broken", {}}})", SHORT_FRAMES));
            request_rename(application, file);
        } else {
            editor_test::write_project(folder, "Broken", SHORT_FRAMES);
            CONJURE_REQUIRE_OK(application.trust().trust(folder, false, "test"));
            CONJURE_REQUIRE_OK(application.request_open_project(folder));
        }
        REQUIRE_FALSE(kit::any_modal_open());
        pump_frames(application, 1);
        CHECK_FALSE(application.has_pending_project_open());
        CHECK(application.context().has_project() == other);
        CHECK(std::filesystem::is_regular_file(folder / "Broken.cnjr") == renamed);
        const std::string problem = application.startup_problem();
        CHECK(problem.find("maxFrameDeltaSeconds") != std::string::npos);
        // The file has its new name although the project is not open, and only this says so.
        CHECK((problem.find("The file was renamed") != std::string::npos) == renamed);

        // The start screen has a place of its own for it. Over the project from before a message says it, once the
        // layer of the new engine is there and has drawn.
        pump_frames(application, 8);
        editor_layer &ui = CONJURE_REQUIRE_NOT_NULL(live_layer<editor_layer>(application));
        editor_workspace &workspace = CONJURE_REQUIRE_NOT_NULL(ui.workspace());
        CHECK(kit::any_modal_open() == other);
        if (other) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(application.context().project()).description().name == "Stays");
        } else {
            CHECK(workspace.start().open_problem() == problem);
        }
        application.shutdown();
    }

    TEST_CASE("regression - #471 a running export does not stop the rename the person agreed to") {
        testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory parent = {};
        editor_application application = {};
        start_windowed(application, editor_test::scratch_editor_options(userConfig.path()));
        create_and_open(application, parent.path(), "Exported");
        const auto file = write_old_project(parent.path() / "Old");
        // As a running export holds it.
        const auto cancel = std::make_shared<bool>(false);
        application.context().set_export_cancel_flag(cancel);
        request_rename(application, file);
        pump_frames(application, 1);
        REQUIRE(application.context().has_project());
        CHECK(application.context().project()->description().name == "Older Game");
        CHECK(std::filesystem::is_regular_file(parent.path() / "Old" / "Older Game.cnjr"));
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(application.startup_problem().empty());
        application.shutdown();
    }

    TEST_CASE("regression - #471 --trust-project answers for an old project too, so only the rename is asked about") {
        testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory parent = {};
        const auto file = write_old_project(parent.path() / "Old");
        editor_options options = editor_test::scratch_editor_options(userConfig.path());
        options.projectPath = file.parent_path();
        SUBCASE("with the flag") {
            options.trustProject = true;
        }
        SUBCASE("without it") {}
        editor_application application = {};
        start_windowed(application, options);
        CHECK(application.context().rename_prompt() != nullptr);
        CHECK_FALSE(application.context().has_project());
        CHECK(application.trust().is_trusted(file.parent_path()) == options.trustProject);
        CHECK(std::filesystem::is_regular_file(file));
        application.shutdown();
    }

    TEST_CASE("editor_layer - a game that holds the cursor has the mouse everywhere, until a pause or a stop") {
        // The windowed editor on the null platform, as above.
        played_editor rig("MouseLook");
        editor_application &application = rig.application;
        editor_context &context = rig.context();
        platform::null_backend *window = rig.window;
        const platform::input &input = rig.input();
        const auto centre_of = [&](std::string_view panel) { return rig.centre_of(panel); };
        const auto focused = [&](std::string_view panel) { return rig.focused(panel); };
        const auto move = [&](const math::vec2 &position) { rig.move(position); };
        const auto click = [&]() { return rig.click(); };
        const auto press_f5 = [&](platform::key_modifier_flags modifiers) {
            (void) rig.press(platform::key::F5, modifiers);
        };
        const math::vec2 picture = centre_of("game");
        const math::vec2 assets = centre_of("assets");

        press_f5(platform::key_modifier_flags::NONE);
        REQUIRE(context.play().state() == play_state::PLAYING);
        // The game takes the cursor while another panel has the focus: its first click gives the Game panel the focus,
        // though ImGui does not see that click.
        REQUIRE(rig.ui->workspace()->show_panel("assets"));
        pump_frames(application, 4);
        move(picture);
        CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::DISABLED));
        CHECK_FALSE(focused("game"));
        CHECK(click());
        REQUIRE(focused("game"));
        // Over another panel, and far outside the window: the game turns and shoots, and none of it is a click there.
        for (const math::vec2 &position : {assets, math::vec2(-4000.0f, 9000.0f)}) {
            move(position);
            CHECK(input.snapshot().mousePosition == position);
            CHECK(click());
            CHECK(focused("game"));
        }
        CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);

        SUBCASE("a captured cursor clicks another panel") {
            // This cursor shows, so the click is the editor's as well: it is a way out.
            CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::CAPTURED));
            move(picture);
            move(assets);
            CHECK(input.snapshot().mousePosition == assets);
            CHECK(focused("game"));
            CHECK(click());
            CHECK(context.play().state() == play_state::PLAYING);
        }
        SUBCASE("the game is paused") {
            // The toolbar's Pause sends this; F5 is the game's key while it holds the mouse.
            press_f5(platform::key_modifier_flags::NONE);
            CHECK(context.play().state() == play_state::PLAYING);
            command_request pause = {};
            pause.name = "play.pause";
            CONJURE_REQUIRE_OK(context.dispatcher().execute(pause));
            pump_frames(application, 2);
            CHECK(context.play().state() == play_state::PAUSED);
        }
        SUBCASE("Shift+F5 stops") {
            press_f5(platform::key_modifier_flags::SHIFT);
            CHECK(context.play().state() == play_state::EDITING);
        }
        SUBCASE("another panel takes the focus") {
            REQUIRE(rig.ui->workspace()->show_panel("assets"));
            pump_frames(application, 4);
            CHECK(context.play().state() == play_state::PLAYING);
        }
        CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        // The first click after it is the editor's.
        move(assets);
        CHECK_FALSE(click());
        CHECK(focused("assets"));
        application.shutdown();
    }

    TEST_CASE("editor_layer - number drags own a hidden pointer until release or interruption (#494)") {
        editor_test::headless_editor editor = {};
        auto &engineContext = editor.context().engine_context();
        platform::null_backend *window = engineContext.window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_focus(true);
        window->simulate_monitor_scale(math::vec2(1.25f));
        const std::string guid = editor.create_entity("Box");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        imgui_frame_scope scope(math::vec2(2000.0f, 1125.0f));
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(engineContext));
        REQUIRE(layer.workspace()->show_panel("inspector"));
        const auto draw = [&] { draw_frame(editor, layer, scope); };
        for (i32 i = 0; i < 5; ++i) {
            draw();
        }
        const kit::frame_record &record = layer.kit().record();
        const kit::record_item *row = record.find("/position");
        REQUIRE(row != nullptr);
        std::optional<math::vec2> field = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::NUMBER_FIELD && row->bounds.contains(item.bounds.centre())) {
                field = item.bounds.centre();
                break;
            }
        }
        REQUIRE(field.has_value());
        const math::vec2 press(std::floor(field->x), std::floor(field->y));
        const auto point = [&](math::vec2 at, bool down) {
            scope.set_mouse(at, down);
            draw();
        };
        const math::vec2 elsewhere(1.0f, 1.0f);
        window->set_cursor_position(elsewhere);
        const auto cursor = editor.context().undo().cursor();
        point(press, false);
        CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        const auto position = [&] {
            const auto got =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
            return got.root()["value"][0].as_f32();
        };
        const auto start = [&] {
            point(press, true);
            REQUIRE(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
            point(math::vec2(8192.0f, press.y), true);
            REQUIRE(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
            REQUIRE(position() > 0.0f);
            CHECK(layer.number_captured());
        };
        math::vec2 expected = press;
        platform::cursor_mode mode = platform::cursor_mode::NORMAL;
        // The other owner is a flight in the Scene view, which says that it holds the pointer. Outside Play the Game
        // panel gives back one that nobody holds.
        SUBCASE("another owner already holds the pointer") {
            mode = platform::cursor_mode::CAPTURED;
            expected = elsewhere;
            editor.context().set_scene_flying(true);
            CONJURE_REQUIRE_OK(window->set_cursor_mode(mode));
            point(press, true);
            point(press, false);
        }
        SUBCASE("the pointer changes hands during a drag") {
            start();
            mode = platform::cursor_mode::HIDDEN;
            expected = elsewhere;
            editor.context().set_scene_flying(true);
            CONJURE_REQUIRE_OK(window->set_cursor_mode(mode));
            draw();
            point(press, false);
        }
        SUBCASE("both directions outside the window still make one Undo step") {
            start();
            const math::vec2 left(-8192.0f, press.y);
            point(left, true);
            CHECK(position() < 0.0f);
            point(left, false);
            CHECK(editor.context().undo().cursor() == cursor + 1);
            (void) editor.ok("history.undo");
            CHECK(position() == 0.0f);
        }
        SUBCASE("Escape gives back the pointer while still held") {
            start();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            draw();
            CHECK(position() == 0.0f);
        }
        SUBCASE("closing the Inspector leaves no field to see a release") {
            start();
            REQUIRE(layer.workspace()->close_panel("inspector"));
            draw();
        }
        SUBCASE("focus loss unlocks immediately without moving another window's pointer") {
            start();
            window->simulate_focus(false);
            CHECK_FALSE(layer.on_event(engineContext, platform::event(platform::focus_event{.focused = false})));
            expected = elsewhere;
        }
        SUBCASE("a game asking for Normal each frame leaves a number drag locked") {
            start();
            (void) editor.ok("play.start");
            for (int frame = 0; frame < 3; ++frame) {
                CONJURE_REQUIRE_OK(editor.context().engine().set_game_cursor_mode(platform::cursor_mode::NORMAL));
                CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
                CHECK(layer.number_captured());
            }
            (void) editor.ok("play.stop");
            layer.on_detach(engineContext);
        }
        SUBCASE("the Game panel only releases a lock of its own on Pause") {
            start();
            game_panel game;
            (void) editor.ok("play.start");
            game.update(editor.context());
            (void) editor.ok("play.pause");
            game.update(editor.context());
            CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
            (void) editor.ok("play.stop");
            CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
            layer.on_detach(engineContext);
        }
        SUBCASE("detaching the workspace unlocks before the next draw") {
            start();
            layer.on_detach(engineContext);
        }
        CHECK_FALSE(layer.number_captured());
        CHECK(window->current_cursor_mode() == mode);
        CHECK(window->cursor_position() == expected);
        editor.context().set_scene_flying(false);
        if (layer.workspace() != nullptr) {
            layer.on_detach(engineContext);
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("editor_layer - the pointer stays in sight while it drags a script value's track, in Play too") {
        editor_test::headless_editor editor = {};
        auto &engineContext = editor.context().engine_context();
        platform::null_backend *window = engineContext.window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_focus(true);
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_info type = {};
        type.fullName = "Game.Grip";
        type.hash = scripting::script_name_hash(type.fullName);
        scripting::script_field_info grip = {};
        grip.name = "grip";
        grip.hash = scripting::script_name_hash(grip.name);
        grip.kind = scripting::script_field_kind::DOUBLE;
        grip.defaultValue = core::json::document::parse("0.25").value();
        grip.meta = core::json::object({{"min", 0}, {"max", 1}});
        type.fields.push_back(std::move(grip));
        runtime->classes_mutable().begin_staging();
        CONJURE_REQUIRE_OK(runtime->classes_mutable().stage_class(std::move(type)));
        runtime->classes_mutable().commit_staging();
        const std::string guid = editor.create_entity("Tyre");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Grip"}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        imgui_frame_scope scope(math::vec2(2000.0f, 1125.0f));
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(engineContext));
        REQUIRE(layer.workspace()->show_panel("inspector"));
        SUBCASE("stopped") {}
        SUBCASE("in Play") {
            (void) editor.ok("play.start");
        }
        const auto draw = [&] { draw_frame(editor, layer, scope); };
        for (i32 i = 0; i < 5; ++i) {
            draw();
        }
        const kit::frame_record &record = layer.kit().record();
        const kit::record_item *row = record.find("/scripts/0/fields/grip");
        REQUIRE(row != nullptr);
        std::optional<kit::rect> field = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::NUMBER_FIELD && row->bounds.contains(item.bounds.centre())) {
                field = item.bounds;
                break;
            }
        }
        REQUIRE(field.has_value());
        const kit::rect track = kit::arrange_number_track(*field, 0.0f, layer.kit().tokens());
        REQUIRE_FALSE(track.empty());
        const auto point = [&](math::vec2 at, bool down) {
            scope.set_mouse(at, down);
            draw();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
            CHECK_FALSE(layer.number_captured());
        };
        const math::vec2 elsewhere(1.0f, 1.0f);
        window->set_cursor_position(elsewhere);
        const math::vec2 press(std::floor(track.max.x - 2.0f), std::floor(field->centre().y));
        const auto cursor = editor.context().undo().cursor();
        point(press, false);
        point(press, false);
        point(press, true);
        CHECK(layer.kit().edits().holds_value());
        // Past the panel's own edge the knob stops at the limit, and the pointer goes on.
        point(math::vec2(5.0f, 5.0f), true);
        CHECK(layer.kit().edits().holds_value());
        const auto got = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        CHECK(got.root()["value"]["scripts"][0]["fields"]["grip"].as_f64(-1.0) == 0.0);
        point(math::vec2(5.0f, 5.0f), false);
        CHECK_FALSE(layer.kit().edits().holds_value());
        CHECK(window->cursor_position() == elsewhere);
        if (editor.context().play().is_editing()) {
            CHECK(editor.context().undo().cursor() == cursor + 1);
        } else {
            (void) editor.ok("play.stop");
        }
        layer.on_detach(engineContext);
    }
#endif

    TEST_CASE("editor_layer - F5 keeps its owner when the game changes cursor mode during Update") {
        using platform::cursor_mode;
        class cursor_change final : public engine::layer {
            public:
                bool armed = false;
                cursor_mode mode = cursor_mode::NORMAL;

            public:
                cursor_change() : layer("Game cursor change") {}

                void on_update(engine::engine_context &context) override {
                    if (armed) {
                        armed = false;
                        CONJURE_REQUIRE_OK(context.app->set_game_cursor_mode(mode));
                    }
                }
        };
        played_editor rig("PlayKeyOwner");
        auto &app = rig.context().engine();
        auto change = std::make_unique<cursor_change>();
        auto &game = *change;
        REQUIRE(app.layers().push_layer(std::move(change)) != nullptr);
        pump_frames(rig.application, 2);
        (void) rig.press(platform::key::F5);
        rig.move(rig.centre_of("game"));
        REQUIRE(rig.click());
        REQUIRE(rig.focused("game"));
        SUBCASE("the game frees the pointer in response to its own F5") {
            CONJURE_REQUIRE_OK(app.set_game_cursor_mode(cursor_mode::DISABLED));
            game.armed = true;
            CHECK(rig.press(platform::key::F5));
            CHECK_FALSE(game.armed);
            CHECK(app.game_cursor_mode() == cursor_mode::NORMAL);
            CHECK(rig.context().play().state() == play_state::PLAYING);
        }
        SUBCASE("the game takes the pointer after the editor has claimed F5") {
            game.mode = cursor_mode::CAPTURED;
            game.armed = true;
            CHECK_FALSE(rig.press(platform::key::F5));
            CHECK_FALSE(game.armed);
            CHECK(rig.context().play().state() == play_state::PAUSED);
        }
    }

    TEST_CASE("editor_layer - F5 uses the last move before the editor got focus") {
        played_editor rig("UnfocusedMove");
        const auto picture = rig.centre_of("game");
        rig.window->simulate_focus(false);
        rig.move(picture);
        rig.window->simulate_focus(true);
        pump_frames(rig.application, 3);
        (void) rig.press(platform::key::F5);
        REQUIRE(rig.context().play().state() == play_state::PLAYING);
        CHECK(rig.input().snapshot().mousePosition == picture);
        CHECK(rig.click());
    }

    TEST_CASE("editor_layer - F5 starts and resumes with a stationary pointer over the Game picture") {
        played_editor rig("StationaryPointer");
        const auto picture = rig.centre_of("game");
        rig.move(picture);
        (void) rig.press(platform::key::F5);
        REQUIRE(rig.context().play().state() == play_state::PLAYING);
        CHECK(rig.input().snapshot().mousePosition == picture);
        CHECK(rig.click());
        REQUIRE(rig.focused("game"));
        CHECK_FALSE(rig.press(platform::key::F5));
        REQUIRE(rig.context().play().state() == play_state::PAUSED);
        const auto after = picture + math::vec2(11.0f, 19.0f);
        rig.move(after);
        REQUIRE(rig.input().snapshot().mousePosition != after);
        (void) rig.press(platform::key::F5);
        REQUIRE(rig.context().play().state() == play_state::PLAYING);
        CHECK(rig.input().snapshot().mousePosition == after);
        CHECK(rig.click());
        rig.window->push_event(platform::mouse_move_event{.position = after + math::vec2(1.0f)});
        pump_frames(rig.application, 1);
        CHECK(rig.input().snapshot().mouseDelta == math::vec2(0.0f));
    }

    TEST_CASE("editor_layer - F5 returns a hidden pointer on resume but Shift+F1 waits for a click") {
        played_editor rig("HiddenPointer");
        auto &app = rig.context().engine();
        (void) rig.press(platform::key::F5);
        rig.move(rig.centre_of("game"));
        REQUIRE(rig.click());
        REQUIRE(rig.focused("game"));
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::HIDDEN));
        CHECK_FALSE(rig.press(platform::key::F5));
        REQUIRE(rig.context().play().state() == play_state::PAUSED);
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        (void) rig.press(platform::key::F5);
        REQUIRE(rig.context().play().state() == play_state::PLAYING);
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::HIDDEN);
        CHECK_FALSE(rig.press(platform::key::F1, platform::key_modifier_flags::SHIFT));
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        REQUIRE(app.game_cursor_released());
        CHECK(rig.click());
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::HIDDEN);
    }

    TEST_CASE("editor_layer - F5 leaves a hidden game cursor visible in the Inspector until Game gets focus") {
        played_editor rig("HiddenResume");
        auto &app = rig.context().engine();
        (void) rig.press(platform::key::F5);
        rig.move(rig.centre_of("game"));
        REQUIRE(rig.click());
        REQUIRE(rig.focused("game"));
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::HIDDEN));
        CHECK_FALSE(rig.press(platform::key::F5));
        REQUIRE(rig.context().play().state() == play_state::PAUSED);
        rig.move(rig.centre_of("inspector"));
        REQUIRE(rig.ui->workspace()->show_panel("inspector"));
        pump_frames(rig.application, 4);
        REQUIRE(rig.focused("inspector"));
        (void) rig.press(platform::key::F5);
        REQUIRE(rig.context().play().state() == play_state::PLAYING);
        REQUIRE(rig.focused("inspector"));
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        CHECK(app.game_cursor_released());
        CHECK(app.game_cursor_mode() == platform::cursor_mode::HIDDEN);
        REQUIRE(rig.ui->workspace()->show_panel("game"));
        pump_frames(rig.application, 4);
        REQUIRE(rig.focused("game"));
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::HIDDEN);
        CHECK_FALSE(app.game_cursor_released());
    }

    TEST_CASE("editor_layer - a hidden game cursor survives a panel switch and a toolbar pause") {
        played_editor rig("HiddenPanel");
        auto &app = rig.context().engine();
        (void) rig.press(platform::key::F5);
        const auto picture = rig.centre_of("game");
        rig.move(picture);
        REQUIRE(rig.click());
        REQUIRE(rig.focused("game"));
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::HIDDEN));
        rig.move(rig.centre_of("assets"));
        (void) rig.click();
        REQUIRE(rig.focused("assets"));
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        REQUIRE(app.game_cursor_released());
        CHECK(app.game_cursor_mode() == platform::cursor_mode::HIDDEN);
        SUBCASE("the focus alone returns") {
            REQUIRE(rig.ui->workspace()->show_panel("game"));
            pump_frames(rig.application, 4);
        }
        SUBCASE("the toolbar sends Pause and Resume after Game lost focus") {
            for (const auto *command : {"play.pause", "play.resume"}) {
                command_request request = {};
                request.name = command;
                CONJURE_REQUIRE_OK(rig.context().dispatcher().execute(request));
                pump_frames(rig.application, 3);
                CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
                CHECK(app.game_cursor_mode() == platform::cursor_mode::HIDDEN);
            }
            REQUIRE(rig.context().play().state() == play_state::PLAYING);
            rig.move(picture);
            CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::NORMAL);
            CHECK(rig.click());
        }
        CHECK(rig.focused("game"));
        CHECK(rig.window->current_cursor_mode() == platform::cursor_mode::HIDDEN);
        CHECK_FALSE(app.game_cursor_released());
    }

    TEST_CASE("editor_layer - Shift+F1 or another panel takes the mouse from a game until a click on its picture") {
        using platform::cursor_mode;
        using platform::key;
        constexpr platform::key_modifier_flags SHIFT = platform::key_modifier_flags::SHIFT;
        played_editor rig("ReleaseMouse");
        engine::application &engine = rig.context().engine();
        const math::vec2 picture = rig.centre_of("game");
        const auto state = [&]() { return rig.context().play().state(); };
        // The delta the game reads in the frame the mouse reaches a place.
        const auto delta_at = [&](const math::vec2 &position) {
            rig.window->push_event(platform::mouse_move_event{.position = position});
            pump_frames(rig.application, 1);
            return rig.input().snapshot().mouseDelta;
        };

        // F5 starts, and pauses and resumes a game that does not hold the mouse; none of it is a key of the game.
        (void) rig.press(key::F5);
        REQUIRE(state() == play_state::PLAYING);
        rig.move(picture);
        CHECK(rig.click());
        REQUIRE(rig.focused("game"));
        CHECK_FALSE(rig.press(key::F5));
        CHECK(state() == play_state::PAUSED);
        (void) rig.press(key::F5);
        CHECK(state() == play_state::PLAYING);

        for (const cursor_mode mode : {cursor_mode::DISABLED, cursor_mode::CAPTURED}) {
            CAPTURE(static_cast<u32>(mode));
            // Held, F5 and every other key are the game's.
            CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(mode));
            pump_frames(rig.application, 2);
            CHECK(rig.click());
            CHECK(rig.press(key::F5));
            CHECK(rig.press(key::W));
            CHECK(state() == play_state::PLAYING);

            CHECK_FALSE(rig.press(key::F1, SHIFT));
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            CHECK(state() == play_state::PLAYING);
            CHECK(rig.press(key::W));

            // A game that asks for the mouse every frame does not get it, nor any move over its picture.
            const math::vec2 last = rig.input().snapshot().mousePosition;
            for (u32 round = 0; round < 3; ++round) {
                CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(mode));
                rig.move(picture + math::vec2(4.0f * static_cast<f32>(round), 10.0f));
                CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
                CHECK(engine.game_cursor_mode() == mode);
                CHECK(rig.input().snapshot().mousePosition == last);
            }

            // Neither do a pause and a resume give it back, nor a click while the game is paused.
            CHECK_FALSE(rig.press(key::F5));
            CHECK(state() == play_state::PAUSED);
            CHECK_FALSE(rig.click());
            (void) rig.press(key::F5);
            CHECK(state() == play_state::PLAYING);
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);

            // The click on the picture does. The game sees neither the click nor a jump of the mouse.
            CHECK_FALSE(rig.click());
            CHECK_FALSE(engine.game_cursor_released());
            CHECK(rig.window->current_cursor_mode() == mode);
            CHECK(delta_at(picture + math::vec2(20.0f, -10.0f)) == math::vec2(0.0f));
            CHECK(delta_at(picture + math::vec2(25.0f, -7.0f)) == math::vec2(5.0f, 3.0f));
            CHECK(rig.click());
            CHECK(rig.press(key::F5));
            CHECK(state() == play_state::PLAYING);
        }

        // Another panel that takes the focus takes the mouse in the same way: by a click where the pointer shows, or
        // from outside.
        for (const cursor_mode mode : {cursor_mode::CAPTURED, cursor_mode::DISABLED}) {
            CAPTURE(static_cast<u32>(mode));
            CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(mode));
            pump_frames(rig.application, 2);
            if (mode == cursor_mode::CAPTURED) {
                rig.move(rig.centre_of("assets"));
                (void) rig.click();
            } else {
                REQUIRE(rig.ui->workspace()->show_panel("assets"));
                pump_frames(rig.application, 4);
            }
            REQUIRE(rig.focused("assets"));
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(mode));
            // The shown pointer over the picture is the game's, as any game has it; a click brings the mode back.
            rig.move(picture);
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            CHECK(rig.input().snapshot().mousePosition == picture);
            CHECK(rig.click());
            CHECK(rig.focused("game"));
            CHECK(rig.window->current_cursor_mode() == mode);
            CHECK(delta_at(picture + math::vec2(20.0f, -10.0f)) == math::vec2(0.0f));
        }

        // A button that was down at Shift+F1 is the game's: letting it go is no click that hands the mouse back.
        CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::CAPTURED));
        rig.move(picture);
        platform::mouse_button_event button = {};
        button.button = platform::mouse_button::LEFT;
        button.action = platform::button_action::PRESS;
        rig.window->push_event(button);
        pump_frames(rig.application, 2);
        CHECK_FALSE(rig.press(key::F1, SHIFT));
        button.action = platform::button_action::RELEASE;
        rig.window->push_event(button);
        pump_frames(rig.application, 3);
        CHECK(engine.game_cursor_released());
        CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);

        // The game opens its own menu meanwhile. After the click it finds the pointer where it is, not where it was.
        const math::vec2 item = picture + math::vec2(-30.0f, 20.0f);
        CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::NORMAL));
        rig.move(item);
        CHECK_FALSE(rig.click());
        CHECK_FALSE(engine.game_cursor_released());
        CHECK(rig.input().snapshot().mousePosition == item);
        CHECK(rig.click());

        // Stop while the editor has the mouse: the next game takes it as usual.
        CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::DISABLED));
        pump_frames(rig.application, 2);
        CHECK_FALSE(rig.press(key::F1, SHIFT));
        REQUIRE(engine.game_cursor_released());
        CHECK_FALSE(rig.press(key::F5, SHIFT));
        CHECK(state() == play_state::EDITING);
        CHECK_FALSE(engine.game_cursor_released());
        CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
        (void) rig.press(key::F5);
        REQUIRE(state() == play_state::PLAYING);
        CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::DISABLED));
        CHECK(rig.window->current_cursor_mode() == cursor_mode::DISABLED);
        rig.application.shutdown();
    }

    TEST_CASE("editor_layer - a paused click cannot restore capture even for the release frame") {
        using platform::cursor_mode;
        played_editor rig("PausedRelease");
        auto &engine = rig.context().engine();
        (void) rig.press(platform::key::F5);
        rig.move(rig.centre_of("game"));
        REQUIRE(rig.click());
        CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::CAPTURED));
        command_request pause = {};
        pause.name = "play.pause";
        CONJURE_REQUIRE_OK(rig.context().dispatcher().execute(pause));
        pump_frames(rig.application, 3);
        REQUIRE(engine.game_cursor_released());
        platform::mouse_button_event button = {};
        button.button = platform::mouse_button::LEFT;
        button.action = platform::button_action::PRESS;
        rig.window->push_event(button);
        pump_frames(rig.application, 2);
        button.action = platform::button_action::RELEASE;
        rig.window->push_event(button);
        // A later Game update would hand a recaptured pointer straight back to the editor.
        pump_frames(rig.application, 1);
        CHECK(engine.game_cursor_released());
        CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
    }

    TEST_CASE("editor_layer - a paused game cannot take the mouse, by a Step either, and has it again after a click") {
        using platform::cursor_mode;
        using platform::key;
        for (const bool everyFrame : {false, true}) {
            CAPTURE(everyFrame);
            played_editor rig("PausedMouse");
            engine::application &engine = rig.context().engine();
            const math::vec2 picture = rig.centre_of("game");
            const auto state = [&]() { return rig.context().play().state(); };
            const auto run = [&](const char *command) {
                command_request request = {};
                request.name = command;
                CONJURE_REQUIRE_OK(rig.context().dispatcher().execute(request));
                if (everyFrame) {
                    // What a script does in the update a Step runs.
                    CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::DISABLED));
                }
                pump_frames(rig.application, 2);
            };
            // With the Scene tab in front the game has no keyboard, so F5 pauses it though it holds the mouse.
            (void) rig.press(key::F5);
            REQUIRE(rig.ui->workspace()->show_panel("viewport"));
            pump_frames(rig.application, 4);
            CONJURE_REQUIRE_OK(engine.set_game_cursor_mode(cursor_mode::DISABLED));
            pump_frames(rig.application, 2);
            (void) rig.press(key::F5);
            REQUIRE(state() == play_state::PAUSED);
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            for (u32 step = 0; step < 2; ++step) {
                run("play.step");
                CHECK(state() == play_state::PAUSED);
                CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            }
            run("play.resume");
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            REQUIRE(rig.ui->workspace()->show_panel("game"));
            pump_frames(rig.application, 4);
            rig.move(picture);
            CHECK_FALSE(rig.click());
            CHECK(rig.window->current_cursor_mode() == cursor_mode::DISABLED);

            // A game that asks for its mode as it ends leaves the editor its pointer.
            run("play.pause");
            run("play.stop");
            CHECK(state() == play_state::EDITING);
            CHECK(rig.window->current_cursor_mode() == cursor_mode::NORMAL);
            CHECK_FALSE(engine.game_cursor_released());
            rig.application.shutdown();
        }
    }

    TEST_CASE("regression - editor.layout.reset reaches the workspace of an attached layer") {
        // Phase A review: the command answered NOT_AVAILABLE in every real editor, because no UI layer registered
        // an editor_ui_host.
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        // The context existed at attach: the layout was decided then (no file yet: the default is due).
        REQUIRE(layer.workspace() != nullptr);
        CHECK(layer.workspace()->default_layout_pending());
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        REQUIRE(layer.workspace()->default_layouts_built() == 1);
        // The user moves the Hierarchy out of its column.
        ImGui::DockBuilderDockWindow("###hierarchy", 0);
        draw_frame(editor, layer, scope);
        const ImGuiWindow *hierarchy = ImGui::FindWindowByName("###hierarchy");
        REQUIRE(hierarchy != nullptr);
        // With the dock chrome every panel window has a dock node of its own (DockingAlwaysTabBar, 04b 3.16.8): out
        // of its column, the Hierarchy floats in one.
        CHECK((hierarchy->DockNode == nullptr || hierarchy->DockNode->IsFloatingNode()));

        const core::json::document answer = editor.ok("editor.layout.reset");
        CHECK(answer.root().is_object());
        CHECK(answer.root().size() == 0);
        CHECK(layer.workspace()->layout_reset_pending());
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        CHECK(layer.workspace()->default_layouts_built() == 2);
        REQUIRE(hierarchy->DockNode != nullptr);
        CHECK_FALSE(hierarchy->DockNode->IsFloatingNode());
        CHECK(hierarchy->DockNode->Pos.x == doctest::Approx(0.0f));
        CHECK(std::filesystem::is_regular_file(layout_path(editor)));

        layer.on_detach(editor.context().engine_context());
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);
    }

    TEST_CASE("editor_layer - the layout is loaded at attach and saved at detach") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        {
            editor_layer layer(editor.context());
            CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
            draw_frame(editor, layer, scope);
            REQUIRE(layer.workspace()->open_panel("history"));
            draw_frame(editor, layer, scope);
            layer.on_detach(editor.context().engine_context());
        }
        const std::string saved = editor_test::read_text_file(layout_path(editor));
        CHECK(saved.find("history=1") != std::string::npos);
        // The next layer finds the file before its first frame: no default layout, the History open again.
        editor_layer next(editor.context());
        CONJURE_REQUIRE_OK(next.on_attach(editor.context().engine_context()));
        CHECK_FALSE(next.workspace()->default_layout_pending());
        REQUIRE(next.workspace()->find_panel("history") != nullptr);
        CHECK(next.workspace()->find_panel("history")->is_open());
        draw_frame(editor, next, scope);
        CHECK(next.workspace()->default_layouts_built() == 0);
        next.on_detach(editor.context().engine_context());
    }

    TEST_CASE("regression - a layer detached while the default layout waits for a display writes no layout") {
        editor_test::headless_editor editor = {};
        {
            // A project opened, then quit, while the window was minimised: the display was 1x1 the whole time.
            imgui_frame_scope scope(math::vec2(1.0f, 1.0f));
            editor_layer layer(editor.context());
            CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
            REQUIRE(layer.workspace()->default_layout_pending());
            layer.on_detach(editor.context().engine_context());
        }
        CHECK_FALSE(std::filesystem::exists(layout_path(editor)));
        // The next session (a new ImGui context, as after a restart) gets the default layout: its window has a size.
        imgui_frame_scope scope{};
        editor_layer next(editor.context());
        CONJURE_REQUIRE_OK(next.on_attach(editor.context().engine_context()));
        CHECK(next.workspace()->default_layout_pending());
        draw_frame(editor, next, scope);
        CHECK(next.workspace()->default_layouts_built() == 1);
        next.on_detach(editor.context().engine_context());
        CHECK(std::filesystem::is_regular_file(layout_path(editor)));
    }

    TEST_CASE("editor_layer - without a project the workspace keeps no layout file") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        CHECK(layer.workspace()->layout_file().empty());
        CHECK(editor.context().ui_host() == &layer);
        imgui_frame_scope scope{};
        draw_frame(editor, layer, scope);
        CHECK(layer.frames_drawn() == 1);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("regression - a layer detached after the context moved to another project writes no layout there") {
        // Code audit: on_detach skips the save when the context's project is no longer the one the layer attached
        // over, so this project's layout is not written into the next project's .conjure folder.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        REQUIRE(layer.workspace()->default_layouts_built() == 1);
        const std::string kept = editor_test::read_text_file(layout_path(editor));
        // A change that only the detach would write: one frame is far below ImGui's saving delay.
        REQUIRE(layer.workspace()->open_panel("history"));
        draw_frame(editor, layer, scope);
        REQUIRE(editor_test::read_text_file(layout_path(editor)) == kept);

        // The layer is not on the engine's stack, so it outlives the restart that rebinds the context.
        const testing::temp_directory other = {};
        CONJURE_REQUIRE_OK(other.write_text(
          "project.cnjr",
          R"({"schema_version": 1, "name": "other", "assets_root": "assets"})"
        ));
        editor.trust_project(other.path());
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other.path()));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        REQUIRE(editor.context().project()->description().name == "other");
        layer.on_detach(editor.context().engine_context());
        CHECK_FALSE(std::filesystem::exists(other.path() / ".conjure" / "editor_layout.ini"));
        CHECK(editor_test::read_text_file(layout_path(editor)) == kept);
    }

    TEST_CASE("editor_layer - a session whose --project could not be opened boots on the start screen, which says "
      "why") {
        // The start-screen boot of a windowed editor (editor_application::falls_back_to_start_screen), headless
        // through editor_options::fallBackToStartScreen.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "nowhere";
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        REQUIRE(application.context().project() == nullptr);
        REQUIRE(application.startup_problem().find("could not be opened") != std::string::npos);
        engine::engine_context &engineContext = application.context().engine_context();
        {
            editor_layer layer(application.context());
            CONJURE_REQUIRE_OK(layer.on_attach(engineContext));
            CHECK(layer.workspace()->layout_file().empty());
            imgui_frame_scope scope{};
            scope.begin_frame();
            layer.on_update(engineContext);
            layer.on_imgui(engineContext);
            scope.end_frame();
            layer.on_frame_end(engineContext);
            CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) != nullptr);
            CHECK(layer.workspace()->start().open_problem() == application.startup_problem());
            layer.on_detach(engineContext);
        }
        application.shutdown();
    }

    TEST_CASE("regression - editor.layout.reset is refused on the start screen, where no layout exists") {
        // The command used to answer {} there while nothing was ever reset: the start screen has no layout, and the
        // workspace that held the request was replaced when a project opened.
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE(editor.context().ui_host() == &layer);
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::PROJECT_NOT_OPEN);
        CHECK_FALSE(layer.workspace()->layout_reset_pending());
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - a theme refresh is recorded and the next frame applies it") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        CHECK_FALSE(layer.theme_refresh_pending());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE(editor.context().ui_host() != nullptr);
        editor.context().ui_host()->request_theme_refresh();
        CHECK(layer.theme_refresh_pending());
        imgui_frame_scope scope{};
        draw_frame(editor, layer, scope);
        CHECK_FALSE(layer.theme_refresh_pending());
        const u32 applied = layer.themes().style_applications();
        CHECK(applied >= 1);
        // A refresh applies again even when nothing seems to have changed.
        editor.context().ui_host()->request_theme_refresh();
        draw_frame(editor, layer, scope);
        CHECK(layer.themes().style_applications() == applied + 1);
        draw_frame(editor, layer, scope);
        CHECK(layer.themes().style_applications() == applied + 1);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - attaching with an ImGui context applies the theme and loads its fonts") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        // An empty font folder of the test's own: the fonts next to the test executable must not decide the case.
        layer.themes().set_font_folders({directory.path() / "fonts"});
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        CHECK(layer.themes().style_applications() == 1);
        CHECK(layer.themes().font_loads() == 1);
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], panel_colour("Midnight")));
        CHECK(ImGui::GetIO().Fonts->IsBuilt());
        // No font file is installed: ImGui's own font at the theme's size, one warning, never an error.
        CHECK(layer.themes().loaded_fonts().ui.empty());
        CHECK(editor.log().contains(core::log_level::WARN, "Inter"));
        draw_frame(editor, layer, scope);
        CHECK(layer.frames_drawn() == 1);
        CHECK(layer.themes().font_loads() == 1);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - the fonts load at the end of a frame, never inside one") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        // Attached without an ImGui context (as here): the first frame applies the colours, its end the fonts.
        CHECK(layer.themes().font_loads() == 0);
        imgui_frame_scope scope{};
        scope.begin_frame();
        layer.on_update(editor.context().engine_context());
        layer.on_imgui(editor.context().engine_context());
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], panel_colour("Midnight")));
        layer.on_frame_end(editor.context().engine_context());
        CHECK(layer.themes().font_loads() == 0);
        scope.end_frame();
        layer.on_frame_end(editor.context().engine_context());
        CHECK(layer.themes().font_loads() == 1);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("regression - editor.theme.set through the protocol re-applies the theme of an attached layer") {
        // Phase B review: the docs said the editor re-applies the theme on a change, and nothing did.
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        draw_frame(editor, layer, scope);
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], panel_colour("Midnight")));
        const core::json::document answer = editor.ok("editor.theme.set", core::json::object({{"name", "Autumn"}}));
        CHECK(answer.root()["active"].as_string() == "Autumn");
        CHECK(layer.theme_refresh_pending());
        draw_frame(editor, layer, scope);
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], panel_colour("Autumn")));
        CHECK_FALSE(layer.theme_refresh_pending());
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - a theme file edited on disk is applied again") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        theme mine = *find_builtin_theme("Deep Ocean");
        mine.name = "On Disk";
        const std::filesystem::path file = write_user_theme(editor, mine);
        (void) editor.context().rescan_themes();
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "On Disk"}}));
        draw_frame(editor, layer, scope);
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], style_colour(mine.colours.panel)));
        // Saved again from a text editor, with a darker panel: the watch reads it and the next frame shows it.
        mine.colours.panel = *parse_theme_colour("#06121a");
        (void) write_user_theme(editor, mine);
        std::error_code error = {};
        const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(file, error);
        REQUIRE_FALSE(error);
        std::filesystem::last_write_time(file, stamp + std::chrono::hours(1), error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().rescan_themes());
        CHECK(editor.context().themes().active().colours.panel == mine.colours.panel);
        draw_frame(editor, layer, scope);
        CHECK(same_colour(ImGui::GetStyle().Colors[ImGuiCol_WindowBg], style_colour(mine.colours.panel)));
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - a layer only ever unregisters itself as the UI host") {
        editor_test::headless_editor editor = {};
        other_host other = {};
        {
            editor_layer layer(editor.context());
            CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
            // A newer layer registered meanwhile (a restart's): detaching the old one leaves it registered.
            editor.context().set_ui_host(&other);
            layer.on_detach(editor.context().engine_context());
            CHECK(editor.context().ui_host() == &other);
        }
        editor.context().set_ui_host(nullptr);
        // A layer destroyed while still registered (attached, never detached) unregisters in its destructor.
        {
            editor_layer layer(editor.context());
            CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
            CHECK(editor.context().ui_host() == &layer);
        }
        CHECK(editor.context().ui_host() == nullptr);
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);
    }

    TEST_CASE("editor_layer - a layout reset before attach or after detach is ignored") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        layer.request_layout_reset();
        CHECK(layer.workspace() == nullptr);
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        layer.request_layout_reset();
        CHECK(layer.workspace()->layout_reset_pending());
        layer.on_detach(editor.context().engine_context());
        layer.request_layout_reset();
        CHECK(layer.workspace() == nullptr);
    }

    TEST_CASE("editor_layer - closing the window with unsaved changes asks first and quits after Discard") {
        editor_test::headless_editor editor = {};
        engine::application &engine = editor.application().engine();
        // Pushed while the engine runs, the layer attaches at the end of the next frame.
        editor_layer *layer = static_cast<editor_layer *>(
          engine.layers().push_layer(create_editor_layer(editor.context()))
        );
        editor.pump();
        REQUIRE(layer->workspace() != nullptr);
        platform::null_backend *window = editor.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        (void) editor.create_entity("Unsaved");

        window->simulate_close();
        editor.pump();
        CHECK_FALSE(engine.is_quit_requested());
        CHECK_FALSE(window->should_close());
        CHECK(layer->workspace()->unsaved_prompt_pending());
        // Cancel keeps the editor running; closing again asks again.
        CONJURE_REQUIRE_OK(layer->workspace()->resolve_unsaved_prompt(editor.context(), unsaved_choice::CANCEL));
        editor.pump();
        CHECK_FALSE(engine.is_quit_requested());
        window->simulate_close();
        editor.pump();
        CHECK_FALSE(engine.is_quit_requested());
        REQUIRE(layer->workspace()->unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(layer->workspace()->resolve_unsaved_prompt(editor.context(), unsaved_choice::DISCARD));
        CHECK(editor.application().is_quit_requested());
        CHECK(engine.is_quit_requested());
    }

    TEST_CASE("editor_layer - closing the window without unsaved changes quits at once") {
        editor_test::headless_editor editor = {};
        engine::application &engine = editor.application().engine();
        (void) engine.layers().push_layer(create_editor_layer(editor.context()));
        editor.pump();
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        platform::null_backend *window = editor.context().engine_context().window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_close();
        editor.pump();
        CHECK(engine.is_quit_requested());
        CHECK(engine.current_exit_code() == engine::exit_code::OK);
    }

    TEST_CASE("editor_layer - a loaded module's icons are in the kit's registry and its panels in the workspace") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        imgui_frame_scope scope{};
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        draw_frame(editor, layer, scope);
        CHECK(layer.module_icons().empty());
        const usize builtinIcons = layer.kit().icons().size();
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);

        // The icon is the kit's while the module is loaded, its panels are the workspace's, open as they ask.
        CHECK(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        CHECK(layer.kit().icons().size() == builtinIcons + 1);
        REQUIRE(layer.module_icons().size() == 1);
        CHECK(layer.module_icons()[0] == editor_test::UI_PLUGIN_ICON);
        CHECK_FALSE(icon_left_out(editor, editor_test::UI_PLUGIN_ICON));
        editor_workspace &workspace = *layer.workspace();
        const editor_panel *kitPanel = workspace.find_panel(editor_test::UI_PLUGIN_KIT_PANEL);
        REQUIRE(kitPanel != nullptr);
        CHECK(kitPanel->is_open());
        CHECK(kitPanel->title() == "Tool");
        CHECK(kitPanel->window_name().ends_with("###test.ui_plugin.tool"));
        CHECK(kitPanel->chrome().decoration().icon == editor_test::UI_PLUGIN_ICON);
        const editor_panel *legacyPanel = workspace.find_panel(editor_test::UI_PLUGIN_LEGACY_PANEL);
        REQUIRE(legacyPanel != nullptr);
        CHECK(legacyPanel->is_open());
        CHECK(editor_test::ui_plugin().kitDraws > 0);
        CHECK(editor_test::ui_plugin().legacyDraws > 0);
        // Each draw noted the stock items it submitted: none for the kit panel, the legacy panel's button.
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_KIT_PANEL) == 0u);
        CHECK(noted_stock_items(editor, editor_test::UI_PLUGIN_LEGACY_PANEL) == 1u);
        const usize missing = layer.kit().icons().missing_warnings();

        // A FULL reload attaches a new binary in the same call: the icon is made again, still one.
        const modules::module_id loaded = editor_test::ui_plugin_id(editor);
        CONJURE_REQUIRE_OK(manager.reload(loaded, modules::reload_scope::FULL));
        REQUIRE(editor_test::ui_plugin().loads == 2);
        draw_frame(editor, layer, scope);
        CHECK(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        CHECK(layer.module_icons().size() == 1);
        CHECK(layer.kit().icons().size() == builtinIcons + 1);

        // The module leaves: its icon and its panels go with it, and no draw asked for the icon meanwhile.
        CONJURE_REQUIRE_OK(manager.unload(editor_test::ui_plugin_id(editor)));
        draw_frame(editor, layer, scope);
        CHECK_FALSE(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        CHECK(layer.kit().icons().size() == builtinIcons);
        CHECK(layer.module_icons().empty());
        CHECK(workspace.find_panel(editor_test::UI_PLUGIN_KIT_PANEL) == nullptr);
        CHECK(workspace.find_panel(editor_test::UI_PLUGIN_LEGACY_PANEL) == nullptr);
        CHECK(layer.kit().icons().missing_warnings() == missing);
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - the stock widgets' fonts get every added character only while a legacy panel is loaded") {
        // This starts an editor of its own, so it comes before the one below.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        imgui_frame_scope scope{};
        layer.themes().set_font_folders({fonts});
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        engine::engine_context &engine = editor.context().engine_context();
        layer.on_update(engine);
        // Without one the atlas holds what the build baked and nothing else: the baked characters, ImGui's tab and
        // the code ligatures' own characters.
        const ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        REQUIRE(atlas.Fonts.Size > 2);
        CHECK(layer.kit().type().added().size() == 0);
        for (const ImFont *font : atlas.Fonts) {
            for (const ImFontGlyph &glyph : font->Glyphs) {
                const char32_t character = glyph.Codepoint;
                const u32 number = static_cast<u32>(character);
                CAPTURE(number);
                const bool baked = kit::text::baked_character_slot(character) < kit::text::BAKED_CHARACTER_COUNT;
                CHECK((baked || character == U'\t' || (character >= 0xE000 && character <= 0xF8FF)));
            }
        }
        const auto stock_has = [&atlas](char32_t character) {
            const ImWchar wanted = static_cast<ImWchar>(character);
            return atlas.Fonts[0]->FindGlyphNoFallback(wanted) != nullptr &&
              atlas.Fonts[1]->FindGlyphNoFallback(wanted) != nullptr;
        };
        CHECK_FALSE(stock_has(0x0141));

        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        const u32 loads = layer.themes().font_loads();
        // As the engine runs a frame: the update inside it, the fonts after it. Nothing asks for a rebuild.
        scope.begin_frame();
        layer.on_update(engine);
        scope.end_frame();
        layer.on_frame_end(engine);
        CHECK(layer.themes().font_loads() == loads);
        CHECK(stock_has(0x0141));
        CHECK(stock_has(0x1EC7));
        CHECK(stock_has(0x2713));
        // The next build keeps them while the panel is there.
        layer.themes().reload_fonts();
        layer.on_frame_end(engine);
        CHECK(stock_has(0x0141));
        // Without it the next build is the plain one again.
        CONJURE_REQUIRE_OK(manager.unload(editor_test::ui_plugin_id(editor)));
        layer.themes().reload_fonts();
        layer.on_frame_end(engine);
        CHECK_FALSE(stock_has(0x0141));
        layer.on_detach(engine);
    }

    TEST_CASE("editor_layer - a module icon the registry refuses is left out with a WARN, a built-in it hit stays") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        imgui_frame_scope scope{};
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        modules::module_manager &manager = *editor.context().modules();
        const usize builtinIcons = layer.kit().icons().size();

        SUBCASE("a file outside the kit's SVG subset") {
            const modules::module_id plugin = editor_test::add_ui_plugin(editor);
            editor_test::ui_plugin().brokenIcon = true;
            CONJURE_REQUIRE_OK(manager.load(plugin));
            draw_frame(editor, layer, scope);
            CHECK(icon_left_out(editor, editor_test::UI_PLUGIN_ICON));
            CHECK_FALSE(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
            CHECK(layer.module_icons().empty());
            // The module's panels still load; the tab asks for the missing icon, which draws the crossed box.
            CHECK(layer.workspace()->find_panel(editor_test::UI_PLUGIN_KIT_PANEL) != nullptr);
        }
        SUBCASE("a name a built-in icon has") {
            const modules::module_id plugin = editor_test::add_ui_plugin(editor);
            editor_test::ui_plugin().iconName = "action.add";
            CONJURE_REQUIRE_OK(manager.load(plugin));
            draw_frame(editor, layer, scope);
            CHECK(icon_left_out(editor, "action.add"));
            CHECK(layer.module_icons().empty());
            CHECK(layer.kit().icons().contains("action.add"));
            // The module leaves and the built-in it could not replace is still there.
            CONJURE_REQUIRE_OK(manager.unload(editor_test::ui_plugin_id(editor)));
            draw_frame(editor, layer, scope);
            CHECK(layer.kit().icons().contains("action.add"));
            CHECK(layer.kit().icons().size() == builtinIcons);
        }
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("editor_layer - detaching takes the module icons out of the kit's registry and stops listening") {
        editor_test::headless_editor editor = {};
        editor_layer layer(editor.context());
        imgui_frame_scope scope{};
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        draw_frame(editor, layer, scope);
        REQUIRE(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        layer.on_detach(editor.context().engine_context());
        CHECK_FALSE(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        CHECK(layer.module_icons().empty());
        // Attached again, it listens again and adds the loaded module's icon back.
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        draw_frame(editor, layer, scope);
        CHECK(layer.kit().icons().contains(editor_test::UI_PLUGIN_ICON));
        layer.on_detach(editor.context().engine_context());
    }

    TEST_CASE("create_editor_layer - returns an editor_layer") {
        editor_test::headless_editor editor = {};
        std::unique_ptr<engine::layer> layer = create_editor_layer(editor.context());
        REQUIRE(layer != nullptr);
        CHECK(layer->name() == "editor-ui");
        CHECK(dynamic_cast<editor_layer *>(layer.get()) != nullptr);
    }
}
