#include "conjure/editor/ui/editor_layer.h"

#include "editor/kit/edit_session.h"
#include "editor/ui/ui_common.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/editor_icon.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/user_settings.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/imgui_layer.h"
#include "conjure/engine/layer_stack.h"
#include "conjure/engine/project.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/file_opener.h"
#include "conjure/platform/file_picker.h"
#include "conjure/platform/input.h"
#include "conjure/platform/key.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"

#include <chrono>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // The icon is cosmetic, so it never fails the attach. FEATURE_UNAVAILABLE is the normal state on macOS
        // and Wayland, where the window shows the bundle's or the desktop file's icon: an INFO line, not a WARN.
        void apply_window_icon(engine::engine_context &engineContext) {
            if (engineContext.window == nullptr) {
                return;
            }
            const core::result<void> applied = apply_editor_icon(*engineContext.window);
            if (applied.has_value()) {
                return;
            }
            if (applied.get_error().is(platform::platform_error::FEATURE_UNAVAILABLE)) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "window icon left to the application bundle or desktop file ({})",
                  applied.get_error().message()
                );
                return;
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text("Couldn't set the window icon.", applied.get_error().message())
            );
        }

        /// <summary>
        /// The system's file picker behind the kit's path fields (#316), for a person at a real window; none for a
        /// session scripts drive. The hook holds the picker, which holds the window: on_detach drops it. The time
        /// the dialog is up does not count against pending requests: the editor could not complete them meanwhile.
        /// </summary>
        [[nodiscard]] kit::path_picker system_path_picker(editor_context &context, platform::window *window) {
            kit::path_picker hook = {};
            if (!context.system_dialogs_enabled() || window == nullptr) {
                return hook;
            }
            const std::shared_ptr<platform::file_picker> picker = std::make_shared<platform::file_picker>(*window);
            hook.unavailable = std::string(picker->unavailable_reason());
            if (!picker->available()) {
                return hook;
            }
            hook.pick = [picker, owner = &context](const kit::path_request &request) -> std::optional<std::string> {
                platform::file_picker_request asked = {};
                const bool folder = request.kind == kit::path_kind::PICK_FOLDER;
                asked.kind = folder ? platform::file_picker_kind::PICK_FOLDER : platform::file_picker_kind::OPEN_FILE;
                if (!request.extensions.empty()) {
                    asked.filters.push_back({std::string(request.filterName), std::string(request.extensions)});
                    asked.filters.push_back({"All files", "*"});
                }
                asked.folder = std::string(request.folder);
                const auto opened = std::chrono::steady_clock::now();
                std::optional<std::string> picked = picker->pick(asked);
                const std::chrono::duration<f64> blocked = std::chrono::steady_clock::now() - opened;
                owner->dispatcher().extend_deadlines(blocked.count());
                return picked;
            };
            return hook;
        }

        /// <summary>
        /// What script.open hands a file to (#422): the desktop, for a session run by a person at a real window; empty
        /// in a --headless, --exec or --export run. It holds the window: on_detach drops it. As with the file picker,
        /// the time the desktop takes does not count against pending requests.
        /// </summary>
        [[nodiscard]] file_open_fn system_file_opener(editor_context &context, platform::window *window) {
            if (!context.system_dialogs_enabled() || window == nullptr) {
                return {};
            }
            return [window, owner = &context](const std::filesystem::path &file, bool showInFolder) {
                const std::string path = support::utf8_from_path(file);
                const auto asked = std::chrono::steady_clock::now();
                const core::result<void> opened = showInFolder ? platform::show_in_file_manager(*window, path) :
                  platform::open_with_default_program(*window, path);
                const std::chrono::duration<f64> blocked = std::chrono::steady_clock::now() - asked;
                owner->dispatcher().extend_deadlines(blocked.count());
                return opened;
            };
        }

        /// <summary>
        /// True for a press of a key that is the editor's while a game plays, though the game has the keyboard:
        /// Shift+F1 (release the mouse), Shift+F5 (stop) and, unless the game holds the mouse, F5 (pause). The
        /// workspace's shortcuts act on them (editor_workspace::handle_global_shortcuts).
        /// </summary>
        [[nodiscard]] bool play_key_of_editor(
          const editor_context &context,
          const platform::key_event &pressed,
          bool gameHasF5
        ) noexcept {
            if (context.play().state() != play_state::PLAYING) {
                return false;
            }
            using platform::key;
            using platform::key_modifier_flags;
            const key_modifier_flags held = pressed.modifiers & (key_modifier_flags::CONTROL |
              key_modifier_flags::SHIFT | key_modifier_flags::ALT | key_modifier_flags::SUPER);
            if (held == key_modifier_flags::SHIFT) {
                return pressed.keyCode == key::F1 || pressed.keyCode == key::F5;
            }
            return held == key_modifier_flags::NONE && pressed.keyCode == key::F5 && !gameHasF5;
        }

        /// <summary>
        /// The layer that shows ImGui what the window receives; nullptr in an engine without one (tests).
        /// </summary>
        [[nodiscard]] engine::imgui_layer *imgui_layer_of(const engine::engine_context &engineContext) {
            if (engineContext.app == nullptr) {
                return nullptr;
            }
            for (const std::unique_ptr<engine::layer> &each : engineContext.app->layers().layers()) {
                if (engine::imgui_layer *found = dynamic_cast<engine::imgui_layer *>(each.get()); found != nullptr) {
                    return found;
                }
            }
            return nullptr;
        }
    }

    editor_layer::editor_layer(editor_context &context) :
        layer("editor-ui"),
        mContext(&context) {
        mThemes.attach_kit(&mKit);
        mThemes.set_typography(&mKit.type());
        if (context.keeps_column_widths()) {
            mKit.set_widths(user_width_store(context));
        }
    }

    editor_layer::~editor_layer() {
        if (mHostRegistered && number_captured() && mContext->ui_host() == this) {
            release_number_pointer(mContext->engine_context(), true);
        }
        unregister_host();
    }

    core::result<void> editor_layer::on_attach(engine::engine_context &engineContext) {
        apply_window_icon(engineContext);
        mKit.set_picker(system_path_picker(*mContext, engineContext.window));
        mContext->set_file_opener(system_file_opener(*mContext, engineContext.window));
        mWorkspace = std::make_unique<editor_workspace>();
        mProjectRoot.clear();
        if (const engine::project *project = mContext->project(); project != nullptr) {
            mProjectRoot = project->root_directory();
            mWorkspace->set_layout_file(std::string(LAYOUT_FILE));
        }
        mWorkspace->create_default_panels(*mContext);
        // The engine attaches this layer between two frames (layer_stack::apply_pending), so the ImGui frame is
        // closed and the layout lands before any window is submitted. Without an ImGui context (tests), the
        // workspace's first draw loads it instead.
        (void) mWorkspace->load_layout(*mContext);
        // The theme as well: a new ImGui context (a project.open restart) starts with ImGui's own style and font.
        // Fonts need the closed frame; without a context the first frame applies the colours and the first frame end
        // the fonts.
        mThemes.request_refresh();
        (void) mThemes.apply_style(*mContext);
        (void) mThemes.load_fonts(*mContext);
        mThemeRefreshPending = false;
        if (engine::imgui_layer *imgui = imgui_layer_of(engineContext); imgui != nullptr) {
            imgui->set_key_claim([this](const platform::key_event &pressed) {
                if (pressed.keyCode == platform::key::F5 && pressed.action == platform::button_action::PRESS) {
                    const bool gameKeys = mWorkspace->game_takes_keys();
                    mWorkspace->mGameOwnsF5 = gameKeys && support::game_holds_cursor(*mContext);
                }
                return play_key_of_editor(*mContext, pressed, mWorkspace->mGameOwnsF5);
            });
        }
        mContext->set_ui_host(this);
        mHostRegistered = true;
        CONJURE_LOG_INFO(LOG_EDITOR, "editor ui attached with {} panel(s)", mWorkspace->open_panel_count());
        return core::result<void>::success();
    }

    void editor_layer::on_detach(engine::engine_context &engineContext) {
        release_number_pointer(engineContext, true);
        if (engine::imgui_layer *imgui = imgui_layer_of(engineContext); imgui != nullptr) {
            imgui->set_key_claim({});
        }
        unregister_host();
        release_module_icons();
        mKit.set_picker({});
        mContext->set_file_opener({});
        // The Theme editor that previewed goes with the workspace; the next layer shows the active theme.
        mThemes.clear_preview();
        if (mWorkspace == nullptr) {
            return;
        }
        // After a project switch the context's file system is the next project's: the layout of this one is not
        // written over there.
        if (auto *view = dynamic_cast<viewport_panel *>(mWorkspace->find_panel("viewport"))) {
            view->end_navigation(*mContext);
        }
        const engine::project *project = mContext->project();
        const bool sameProject = project != nullptr && project->root_directory() == mProjectRoot;
        if (sameProject) {
            const core::result<void> saved = mWorkspace->save_layout(*mContext);
            // INVALID_STATE: no ImGui context (a test without a frame scope), so no layout to save.
            if (!saved.has_value() && !saved.get_error().is(core::error_code::INVALID_STATE)) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("The layout could not be saved.", saved.get_error().message())
                );
            }
        }
        mWorkspace.reset();
    }

    void editor_layer::on_update(engine::engine_context &engineContext) {
        (void) engineContext;
        if (mWorkspace != nullptr) {
            sync_module_icons();
            mWorkspace->update(*mContext);
        }
    }

    void editor_layer::update_number_pointer(engine::engine_context &engineContext) {
        platform::window *window = engineContext.window;
        const auto press = mKit.edits().number_press(number_captured());
        if (!press || window == nullptr || !window->is_focused() || kit::application_focus_lost()) {
            release_number_pointer(engineContext, true);
            return;
        }
        if (!number_captured()) {
            if (window->current_cursor_mode() != platform::cursor_mode::NORMAL) {
                return;
            }
            // The platform keeps reporting logical motion past either screen edge. The field still applies its
            // ordinary threshold, speed, and modifiers, and an unmoved click still enters text on release.
            const auto locked = window->set_cursor_mode(platform::cursor_mode::DISABLED);
            if (!locked.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    "Couldn't lock the pointer while editing a number.",
                    locked.get_error().message()
                  )
                );
                return;
            }
            mNumberPress = press;
            if (engineContext.input != nullptr) {
                engineContext.input->skip_next_mouse_delta();
            }
        } else if (window->current_cursor_mode() != platform::cursor_mode::DISABLED) {
            // Another owner changed the mode. Neither restore over it nor take it back mid-gesture.
            mNumberPress.reset();
            return;
        }
        // While playing, virtual positions still belong to the field even beyond the Game panel.
        kit::capture_input();
    }

    void editor_layer::release_number_pointer(engine::engine_context &engineContext, bool restore) {
        if (!mNumberPress) {
            return;
        }
        platform::window *window = engineContext.window;
        if (window != nullptr && window->current_cursor_mode() == platform::cursor_mode::DISABLED) {
            const auto released = window->set_cursor_mode(platform::cursor_mode::NORMAL);
            if (!released.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    "Couldn't release the pointer while editing a number.",
                    released.get_error().message()
                  )
                );
                return;
            }
            if (restore && window->is_focused() && !kit::application_focus_lost()) {
                // A Wayland lock restores its own origin. Other backends can also correct for motion between
                // the press and the frame that took the lock, without scaling to framebuffer or desktop pixels.
                if (window->native_handle().kind != platform::native_handle_kind::WAYLAND) {
                    window->set_cursor_position(*mNumberPress);
                }
                kit::restore_pointer(*mNumberPress);
            }
            if (engineContext.input != nullptr) {
                engineContext.input->skip_next_mouse_delta();
            }
        }
        mNumberPress.reset();
    }

    void editor_layer::on_imgui(engine::engine_context &engineContext) {
        if (mWorkspace == nullptr || !support::frame_is_open()) {
            return;
        }
        // Colours and metrics before any window is submitted this frame, so the whole frame shows one theme.
        if (mThemeRefreshPending) {
            mThemeRefreshPending = false;
            mThemes.request_refresh();
        }
        (void) mThemes.apply_style(*mContext);
        // A module that came after on_update has its icons before its panels draw.
        sync_module_icons();
        const kit::current_kit_scope kitScope(mKit);
        mKit.begin_frame();
        mWorkspace->draw(*mContext);
        update_number_pointer(engineContext);
        (void) mKit.end_frame();
        // The glyphs this frame's texts added are in the texture before the renderer draws them.
        (void) mThemes.upload_glyphs(*mContext);
        if (mFramesDrawn == 0 && engineContext.app != nullptr && engineContext.app->desc().opening) {
            engineContext.app->desc().opening->drawn = true;
        }
        ++mFramesDrawn;
    }

    void editor_layer::on_frame_end(engine::engine_context &engineContext) {
        (void) engineContext;
        if (mWorkspace == nullptr) {
            return;
        }
        // The frame was rendered: the atlas is unlocked, and the next NewFrame takes the rebuilt one.
        (void) mThemes.load_fonts(*mContext);
    }

    bool editor_layer::on_event(engine::engine_context &engineContext, const platform::event &event) {
        if (const auto *focus = platform::event_as<platform::focus_event>(event); focus != nullptr && !focus->focused) {
            // There may be no frame until focus returns.
            release_number_pointer(engineContext, false);
        }
        // Files dropped on the window: their paths live until the next pump, so the workspace copies them for its
        // next draw (the Assets panel imports a drop on it).
        const platform::drop_files_event *drop = platform::event_as<platform::drop_files_event>(event);
        if (drop != nullptr && mWorkspace != nullptr) {
            mWorkspace->drop_files(drop->paths);
        }
        // The engine's imgui_layer consumes what ImGui wants; the panels read ImGui's own input state.
        return false;
    }

    bool editor_layer::on_close_request(engine::engine_context &engineContext) {
        (void) engineContext;
        return mWorkspace != nullptr && mWorkspace->request_close(*mContext);
    }

    void editor_layer::request_layout_reset() {
        if (mWorkspace != nullptr) {
            mWorkspace->request_layout_reset();
        }
    }

    void editor_layer::request_theme_refresh() {
        mThemeRefreshPending = true;
    }

    void editor_layer::unregister_host() noexcept {
        if (!mHostRegistered) {
            return;
        }
        mHostRegistered = false;
        // rebind() forgets the host of a layer that belonged to the old engine; a newer layer may be registered now.
        if (mContext->ui_host() == this) {
            mContext->set_ui_host(nullptr);
        }
    }

    void editor_layer::sync_module_icons() {
        editor_module_consumer &consumer = mContext->module_consumer();
        if (&consumer != mModuleConsumer || !mModuleRecords.is_active()) {
            // The first sync, or another consumer (a context rebound to another engine): listen to this one.
            mModuleConsumer = &consumer;
            mModuleRecords = consumer.on_records_changed().subscribe([this]() {
                mModuleIconsChanged = true;
            });
            mModuleIconsChanged = true;
        }
        if (!mModuleIconsChanged) {
            return;
        }
        mModuleIconsChanged = false;
        // Every module icon is made again, not only those of the module that changed: a FULL reload detaches and
        // attaches the module in one call (code sweep F116). The registry keeps no pointer into the module.
        kit::icon_registry &icons = mKit.icons();
        for (const std::string &name : mModuleIcons) {
            (void) icons.remove(name);
        }
        mModuleIcons.clear();
        for (const module_icon_entry &entry : consumer.icons()) {
            const core::result<void> added = icons.add(entry.name, entry.svg);
            if (!added.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "module '{}': icon '{}' left out: {}",
                  entry.owner,
                  entry.name,
                  added.get_error().message()
                );
                continue;
            }
            mModuleIcons.push_back(entry.name);
        }
    }

    void editor_layer::release_module_icons() {
        kit::icon_registry &icons = mKit.icons();
        for (const std::string &name : mModuleIcons) {
            (void) icons.remove(name);
        }
        mModuleIcons.clear();
        mModuleRecords.release();
        mModuleConsumer = nullptr;
        mModuleIconsChanged = false;
    }

    std::unique_ptr<engine::layer> create_editor_layer(editor_context &context) {
        return std::make_unique<editor_layer>(context);
    }

    kit::width_store user_width_store(editor_context &context) {
        kit::width_store store = {};
        store.find = [&context](std::string_view key) -> std::optional<f32> {
            const auto &widths = context.user_settings().columnWidths;
            const auto found = widths.find(key);
            return found != widths.end() ? std::optional<f32>(found->second) : std::nullopt;
        };
        store.remember = [&context, warned = false](std::string_view key, std::optional<f32> width) mutable {
            set_column_width(context.user_settings(), key, width);
            const core::result<editor_user_settings> written = update_user_settings(
              context.user_config_directory(),
              [key, width](editor_user_settings &settings) {
                  set_column_width(settings, key, width);
              }
            );
            if (!written.has_value() && !context.user_config_directory().empty() && !std::exchange(warned, true)) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    std::format("Couldn't save column widths for '{}'.", key),
                    written.get_error().message(),
                    "The widths last for this session. This warning appears once."
                  )
                );
            }
        };
        return store;
    }
}
