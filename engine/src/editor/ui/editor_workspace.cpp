#include "conjure/editor/ui/editor_workspace.h"

#include "editor/core/commands/asset_duplicate.h"
#include "editor/core/project_rename.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/script_build.h"
#include "editor/kit/edit_session.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/folder_picker.h"
#include "editor/ui/new_project_form.h"
#include "editor/ui/own_layouts.h"
#include "editor/ui/panels/model_preview.h"
#include "editor/ui/panels/priority_list.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/safe_mode_bar.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/ai_session_panel.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/console_panel.h"
#include "conjure/editor/ui/panels/export_dialog.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"
#include "conjure/editor/ui/panels/history_panel.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/panels/persist_panel.h"
#include "conjure/editor/ui/panels/preferences_panel.h"
#include "conjure/editor/ui/panels/profiler_panel.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"
#include "conjure/editor/ui/panels/theme_editor_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/ui/panels/widget_gallery_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/clock.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        using builtin_factory = std::unique_ptr<editor_panel> (*)(const property_drawer_registry &drawers);

        // The registry name of the Persist panel, which a new pin brings forward and whose rows go to their pins.
        constexpr std::string_view PERSIST_PANEL = "persist";

        struct builtin_panel {
            const char *name = "";
            const char *title = "";
            bool openByDefault = true;
            builtin_factory create = nullptr;
            bool window = false;
            bool listed = true;
        };

        template <typename PanelType>
        [[nodiscard]] std::unique_ptr<editor_panel> make_panel(const property_drawer_registry &drawers) {
            if constexpr (std::is_constructible_v<PanelType, const property_drawer_registry &>) {
                return std::make_unique<PanelType>(drawers);
            } else {
                (void) drawers;
                return std::make_unique<PanelType>();
            }
        }

        // The built-in panels in the order of the Window menu (docs/design/04_editor.md 3.14). The name is the
        // registry name and the layout key: every panel window is "<title>###<name>", so a saved layout survives a
        // title change. One entry per panel, each with its own factory.
        constexpr builtin_panel BUILTIN_PANELS[] = {
            {"viewport", "Scene", true, &make_panel<viewport_panel>},
            {"game", "Game", true, &make_panel<game_panel>},
            {"hierarchy", "Hierarchy", true, &make_panel<hierarchy_panel>},
            {"inspector", "Inspector", true, &make_panel<inspector_panel>},
            {asset_properties_panel::REGISTRY_NAME, "Properties", false, &make_panel<asset_properties_panel>},
            {"project_settings", "Project Settings", false, &make_panel<project_settings_panel>, true},
            // Opened from the Edit menu, which is there without a project too.
            {preferences_panel::REGISTRY_NAME, "Preferences", false, &make_panel<preferences_panel>, true, false},
            {asset_browser_panel::REGISTRY_NAME, "Assets", true, &make_panel<asset_browser_panel>},
            {"persist", "Persist", true, &make_panel<persist_panel>},
            {"console", "Console", true, &make_panel<console_panel>},
            {"history", "History", false, &make_panel<history_panel>},
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            {"priority_list", "Priority List", false, &make_panel<priorities::priority_list>},
#endif
            {"profiler", "Profiler", false, &make_panel<profiler_panel>},
            {"ai_session", "AI Session", false, &make_panel<ai_session_panel>},
            {"export", "Export", false, &make_panel<export_dialog>},
            {theme_editor_panel::REGISTRY_NAME, "Themes", false, &make_panel<theme_editor_panel>},
            {widget_gallery_panel::REGISTRY_NAME, "Widget gallery", false, &make_panel<widget_gallery_panel>},
        };

        // The owner of the built-in panels; every other owner is a module's (editor_module_consumer refuses a module of
        // this name).
        constexpr std::string_view BUILTIN_OWNER = "editor";

        // The tab's context menu (docs/design/04b_editor_widget_kit.md 3.16.8): its popup, opened at the workspace's
        // own id stack level, and its items' keys.
        constexpr std::string_view TAB_MENU_KEY = "panel_tab_menu";
        constexpr std::string_view CLOSE_ITEM = "close";
        constexpr std::string_view CLOSE_OTHERS_ITEM = "close_others";
        constexpr std::string_view UNDOCK_ITEM = "undock";
        constexpr std::string_view RESET_LAYOUT_ITEM = "reset_layout";

        // The project trust question (D27): its dialog's popup key, opened at the workspace's own id stack level, and
        // its title.
        constexpr std::string_view TRUST_DIALOG_KEY = "trust_project";
        constexpr std::string_view IMPORT_WAIT_KEY = "import_wait";
        constexpr std::string_view UNRECORDED_DIALOG_KEY = "unrecorded_change";

        // Where Save As... of a recovered scene starts: beside its file, under the first free name, counted as
        // Duplicate counts. A scene that was never saved is told by its name and starts where a new one is saved.
        [[nodiscard]] std::string recovered_path(editor_context &context, std::string_view scene) {
            constexpr std::string_view SCHEME = "assets://";
            constexpr std::string_view ENDING = ".scene.json";
            constexpr std::string_view SUFFIX = "_recovered";
            auto stem = std::format("scenes/{}", scene.empty() ? "untitled" : scene);
            if (scene.starts_with(SCHEME)) {
                stem = scene.substr(SCHEME.size());
                if (core::str::iends_with(stem, ENDING)) {
                    stem.resize(stem.size() - ENDING.size());
                }
            }
            // "level_recovered" and "level_recovered 2" were saved from a copy before. Only their number goes up.
            std::string_view unnumbered = stem;
            const auto last = unnumbered.find_last_not_of("0123456789");
            if (last != std::string_view::npos && last + 1 != unnumbered.size() && unnumbered[last] == ' ') {
                unnumbered = unnumbered.substr(0, last);
            }
            if (!core::str::iends_with(unnumbered, SUFFIX)) {
                stem += SUFFIX;
            }
            const auto name = duplicating::first_free_name(context, stem, ENDING);
            return std::format("{}{}", SCHEME, name.has_value() ? name.value() : std::format("{}{}", stem, ENDING));
        }
    }

    editor_workspace::editor_workspace() :
        mLayouts(std::make_unique<layout_menu_state>()),
        mAssetPicker(std::make_unique<asset_picker>()),
        mLocation(std::make_unique<support::folder_picker>()),
        mSaveLocation(std::make_unique<support::folder_picker>()),
        mLocateTree(std::make_unique<support::prompt_tree>()),
        mNewProject(std::make_unique<new_project_form>()) {
        mToolbar.mLayouts = mLayouts.get();
    }

    editor_workspace::~editor_workspace() {
        release_settings_handler();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Panels

    void editor_workspace::create_default_panels(editor_context &context) {
        mPendingImportQuery = std::make_shared<editor_context::pending_import_query>([this](editor_context &current) {
            auto *panel = dynamic_cast<asset_properties_panel *>(find_panel(asset_properties_panel::REGISTRY_NAME));
            return panel != nullptr ? panel->waiting_files(current) : std::string{};
        });
        context.set_pending_import_query(mPendingImportQuery);
        mPendingListQuery = std::make_shared<editor_context::pending_list_query>([this](editor_context &current) {
            auto *panel = dynamic_cast<project_settings_panel *>(find_panel("project_settings"));
            return panel != nullptr ? panel->list_question(current) : std::string{};
        });
        context.set_pending_list_query(mPendingListQuery);
        const property_drawer_registry *drawers = &mDrawers;
        for (const builtin_panel &builtin : BUILTIN_PANELS) {
            panel_descriptor descriptor = {};
            descriptor.name = builtin.name;
            descriptor.title = builtin.title;
            descriptor.owner = std::string(BUILTIN_OWNER);
            descriptor.openByDefault = builtin.openByDefault;
            descriptor.window = builtin.window;
            descriptor.listed = builtin.listed;
            const builtin_factory create = builtin.create;
            descriptor.create = [create, drawers]() -> std::unique_ptr<editor_panel> {
                return create(*drawers);
            };
            mPanels.add(std::move(descriptor));
        }
        for (const panel_descriptor &descriptor : mPanels.descriptors()) {
            if (descriptor.openByDefault) {
                (void) open_panel(descriptor.name);
            }
        }
    }

    bool editor_workspace::open_panel(std::string_view name) {
        if (editor_panel *existing = find_panel(name); existing != nullptr) {
            existing->set_open(true);
            return true;
        }
        const panel_descriptor *descriptor = mPanels.find(name);
        if (descriptor == nullptr || !descriptor->create) {
            return false;
        }
        panel_instance instance = {};
        instance.name = std::string(name);
        instance.panel = descriptor->create();
        if (instance.panel == nullptr) {
            return false;
        }
        instance.panel->set_registry_name(name);
        instance.panel->mSharedPicker = mAssetPicker.get();
        if (auto *viewport = dynamic_cast<viewport_panel *>(instance.panel.get())) {
            // The workspace can guard F across all panels, including dialogs opened after the Scene panel drew.
            viewport->mWorkspaceShortcuts = true;
        }
        instance.panel->set_open(true);
        instance.lastOpen = true;
        // draw() walks the instances by index, so appending here while a panel draws is safe.
        mInstances.push_back(std::move(instance));
        return true;
    }

    bool editor_workspace::show_panel(std::string_view name) {
        if (!open_panel(name)) {
            return false;
        }
        mPanelToShow.assign(name);
        return true;
    }

    bool editor_workspace::close_panel(std::string_view name) {
        const usize before = mInstances.size();
        std::erase_if(mInstances, [this, name](panel_instance &entry) {
            if (entry.name != name) {
                return false;
            }
            if (asset_properties_panel::file_tab(name)) {
                entry.panel->set_open(false);
                mRetiringFiles.push_back(std::move(entry.panel));
            }
            return true;
        });
        return mInstances.size() != before;
    }

    editor_panel *editor_workspace::find_panel(std::string_view name) noexcept {
        for (panel_instance &entry : mInstances) {
            if (entry.name == name) {
                return entry.panel.get();
            }
        }
        return nullptr;
    }

    void editor_workspace::sync_module_panels(editor_context &context) {
        editor_module_consumer &consumer = context.module_consumer();
        // The inspector's drawers look the modules' drawers up as they draw (kit_drawer_desc, 04b 3.16.9).
        mDrawers.set_module_drawers(&consumer);
        if (&consumer != mModuleConsumer || !mModulePanelsSubscription.is_active()) {
            // The first sync, or another consumer (one that died, a context of another engine): listen to this one
            // and take its panels as new.
            mModuleConsumer = &consumer;
            mModulePanelsSubscription = consumer.on_records_changed().subscribe([this]() {
                mModulePanelsChanged = true;
            });
            mModulePanelsChanged = true;
        }
        // A frame in which no module came or went does nothing (code sweep F530).
        if (!mModulePanelsChanged) {
            return;
        }
        mModulePanelsChanged = false;
        // Every module panel is made again, not only those of the module that changed: a FULL reload detaches and
        // attaches the module in one call, so an entry with the same registry name may hold the draw function and
        // user data of a new binary while the old descriptor and instance still point into the unloaded one (code
        // sweep F116). The window keeps its "<title>###<name>" identity, and with it its place in the layout.
        remove_module_panels();
        for (const module_panel_entry &entry : consumer.panels()) {
            mPanels.add_module_panel(entry);
            if (mPanels.find(entry.name) == nullptr) {
                continue;
            }
            bool open = entry.open_by_default();
            (void) saved_open_state(entry.name, open);
            if (open) {
                (void) open_panel(entry.name);
            }
        }
    }

    bool editor_workspace::game_takes_keys() noexcept {
        const auto *game = dynamic_cast<const game_panel *>(find_panel("game"));
        return game != nullptr && game->is_open() && game->routes_keyboard_to_game();
    }

    void editor_workspace::update(editor_context &context) {
        const bool preview = context.viewed_prefab() != nullptr;
        if (!preview) {
            sync_module_panels(context);
        }
        for (const auto &panel : mRetiringFiles) {
            panel->update(context);
            (void) mDockChrome.close(panel->chrome());
        }
        mRetiringFiles.clear();
        // preview_world replaces extraction for every submitted view. Reserve a
        // frame before Scene, Game, or the prefab can submit. Captures go first.
        for (auto &entry : mInstances) {
            if (entry.name.starts_with(asset_properties_panel::MODEL_PREFIX)) {
                entry.panel->update(context);
                if (!mModels) {
                    mModels = std::make_unique<model_turns>();
                }
            }
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (mModels) {
            auto *scene = dynamic_cast<viewport_panel *>(find_panel("viewport"));
            auto *game = dynamic_cast<game_panel *>(find_panel("game"));
            const bool level = (scene && scene->is_open() && scene->mDrawnSinceUpdate) ||
              (game && game->is_open() && game->mDrawnSinceUpdate);
            auto claim = level ? picture_claim::SHARE : picture_claim::NONE;
            if (preview) {
                const bool movingModel = std::ranges::any_of(mInstances, [](const panel_instance &entry) {
                    const auto *panel = dynamic_cast<const asset_properties_panel *>(entry.panel.get());
                    return panel && panel->dragging_model();
                });
                claim = mPrefabScreen ? mPrefabScreen->claim_picture(context, movingModel) : picture_claim::RESERVE;
            }
            const bool busy = context.screenshots().pending_count() || !context.renderer() ||
              !context.renderer()->submitted_views().empty();
            const bool held = mModels->choose(busy ? 0 : mInstances.size(), claim,
              core::default_clock().now_seconds(), [&](usize index) {
                  const auto &entry = mInstances[index];
                  if (!entry.name.starts_with(asset_properties_panel::MODEL_PREFIX)) {
                      return false;
                  }
                  auto *panel = dynamic_cast<asset_properties_panel *>(entry.panel.get());
                  return panel && panel->submit_model(context);
              });
            if (mPrefabScreen) {
                mPrefabScreen->hold_picture(held);
            }
            if (scene) {
                scene->mHoldPicture = held;
            }
            if (game) {
                game->mHoldPicture = held;
            }
        }
#endif
        // Leave level updates (including the Scene and Game cameras) alone while viewing a prefab.
        for (panel_instance &entry : mInstances) {
            if (!entry.name.starts_with(asset_properties_panel::MODEL_PREFIX) &&
              (!preview || asset_properties_panel::file_tab(entry.name))) {
                entry.panel->update(context);
            }
        }
        // Release preview jobs, textures and voices before retiring a session-only file tab.
        std::erase_if(mInstances, [this](const panel_instance &entry) {
            if (entry.panel->is_open() || !asset_properties_panel::file_tab(entry.name)) {
                return false;
            }
            (void) mDockChrome.close(entry.panel->chrome());
            return true;
        });
    }

    void editor_workspace::draw(editor_context &context) {
        // A displaced field can return much later with the same id. Drop both texts before any
        // field from a different project, scene or Play session can collect them.
        const auto syncText = [&]() {
            if (auto *kit = kit::current()) {
                const auto scene = context.scene_generation();
                const auto session = context.play().session_changes();
                if (mTextScene && (*mTextScene != scene || mTextSession != session)) {
                    kit->edits().discard_text();
                }
                mTextScene = scene;
                mTextSession = session;
            }
        };
        syncText();
        // Component fields can have the same id after Play or Stop. A drag belongs to its original scene.
        if (mValueMoment && *mValueMoment != context.moment()) {
            if (auto *kit = kit::current(); kit != nullptr) {
                kit->edits().release_held_value();
            }
        }
        mValueMoment.reset();
        context.set_value_drag(false);
        if (!support::frame_is_open()) {
            // A drop is for the frame it came in, not a later one.
            mDroppedFiles.clear();
            mDropWaitFrames = 0;
            return;
        }
        // The dock chrome on this frame's context: the floating nodes of the next NewFrame take its font and metrics.
        mDockChrome.begin_frame();
        if (!context.viewed_prefab() && mPrefabScreen) {
            mPrefabScreen->release(context);
            mPrefabScreen.reset();
        }
        // A panel hidden since the last frame ended (an agent, a module) leaves its node before the dockspace lays
        // the node's bar out.
        retire_closed_tabs();
        if (mModulePanelsChanged) {
            // A module came, went or was reloaded after update(): before the Window menu or a panel can reach a
            // module panel, it is made again from the binary loaded now.
            sync_module_panels(context);
        }
        if (!context.has_project()) {
            mInPlay = false;
            mRevealGame = false;
            mPlayReturn = {};
            // Nowhere to import a drop to.
            mDroppedFiles.clear();
            mDropWaitFrames = 0;
            // The start screen replaces the dockspace and the panels until a project is open (3.14, F105).
            draw_menu_bar(context);
            mStartScreen.draw(context);
            // Preferences and themes are per-user, not per-project: they work on the start screen too.
            for (usize index = 0; index < mInstances.size(); ++index) {
                const std::string &name = mInstances[index].name;
                if (name == theme_editor_panel::REGISTRY_NAME || name == preferences_panel::REGISTRY_NAME) {
                    draw_panel(context, mInstances[index]);
                }
            }
            hide_requested_panels();
            // Its tab's context menu is how the Themes panel closes here: the Window menu needs a project.
            draw_tab_menu(context);
            draw_dialogs(context);
            // A project that nobody answered for is asked about over the start screen: the editor starts without it.
            draw_trust_prompt(context);
            draw_prompts();
            report_failed_open(context);
            paint_dock_chrome();
            retire_closed_tabs();
            ++mFramesDrawn;
            return;
        }
        if (!mLayoutLoaded) {
            // The UI layer loads the layout when it attaches; a workspace drawn without one loads it here, before
            // anything is docked this frame.
            (void) load_layout(context);
        }
        if (mLayoutResetRequested) {
            mLayoutResetRequested = false;
            mLayouts->active.clear();
            mLayouts->fronts.clear();
            mLayouts->action = layout_action::NONE;
            reset_open_states();
            mDefaultLayoutPending = true;
        }
        bool built = mLayouts->action == layout_action::USE && use_layout();
        if (mDefaultLayoutPending && build_default_layout()) {
            mDefaultLayoutPending = false;
            ++mDefaultLayoutsBuilt;
            built = true;
        }
        // A panel can open or answer a question while it draws. Keep the closing frame for the dialog too.
        const bool modalAtStart = kit::any_modal_open();
        submit_dockspace();
        // The bars after the dockspace: each side bar reserves its strip of the work area from the next frame on.
        draw_menu_bar(context);
        if (context.viewed_prefab() && !mPrefabScreen) {
            mPrefabScreen = std::make_unique<prefab_screen>();
        }
        mToolbar.draw(context, mPrefabScreen && context.viewed_prefab() ? &mPrefabScreen->gizmo() : scene_gizmo());
        syncText();     // the menu or toolbar can start or stop Play before the Inspector draws
        if (context.safe_mode()) {
            const kit::disabled_scope locked(context.viewed_prefab() != nullptr);
            if (safe_mode_bar::draw()) {
                trust_and_reload(context);
            }
        }
        mStatusBar.draw(context);
        update_play_tabs(!context.play().is_editing(), context.user_settings().showOnPlay, built);
        // The pump used the last picture's keyboard handoff. Keep it for Scene regardless of panel draw order.
        if (auto *scene = dynamic_cast<viewport_panel *>(find_panel("viewport")); scene != nullptr) {
            scene->mGameKeys = game_takes_keys();
        }
        // Files dropped on the window go to the Assets panel, which imports them if they were dropped on it.
        if (context.viewed_prefab()) {
            // Leave edits, selection, the camera and all other panel state on the level.
            mDroppedFiles.clear();
            mDropWaitFrames = 0;
            const bool opening = mPrefabScreen->begin(context);
            if (opening) {
                // An asset's Properties may be in front of the Inspector when opened from Assets.
                if (const auto *panel = find_panel("inspector"); panel && panel->is_open()) {
                    (void) bring_forward("inspector");
                }
                (void) show_panel("viewport");
            }
            for (auto &entry : mInstances) {
                draw_panel(context, entry);
            }
            hide_requested_panels();
            settle_default_tabs();
            settle_front_panel();
            if (opening) {
                // A focused picture can win the tab selection after SetNextWindowFocus. Select Scene
                // in the dock too, retrying while the tab joins its bar, as for a panel opened from a menu.
                (void) bring_forward("viewport");
                settle_front_panel();
            }
            draw_dialogs(context);
            draw_import_wait(context);
            draw_prompts();
            paint_dock_chrome();
            retire_closed_tabs();
            if (kit::require_kit().edits().holds_value()) {
                mValueMoment = context.moment();
                context.set_value_drag(true);
            }
            mPrefabScreen->finish(context);
            if (mAfterPrefab && !mPrefabScreen->exiting()) {
                mAfterPrefab.reset();      // cancelled at any depth
            } else if (mAfterPrefab && !context.viewed_prefab()) {
                auto action = *std::exchange(mAfterPrefab, std::nullopt);
                const auto next = guard_action(context, std::move(action));
                if (!next.has_value()) {
                    show_message(next.get_error().message());
                }
            }
            ++mFramesDrawn;
            return;
        }
        const bool dropOffered = offer_drop_if_placed();
        // Source from the preceding frame, so either panel may draw first on the release frame.
        auto *inspector = dynamic_cast<inspector_panel *>(find_panel("inspector"));
        if (inspector != nullptr) {
            const auto *source = dynamic_cast<hierarchy_panel *>(find_panel("hierarchy"));
            const bool valid = source != nullptr && source->is_open() && source->mDragMoment == context.moment() &&
              source->mDragHolder == context.selection().primary();
            inspector->mObjects.tree = valid ? source->mDragTree : 0;
            inspector->mObjects.reveal.clear();
        }
        mAssetPicker->begin(context);
        if (auto *kit = kit::current(); kit != nullptr) {
            kit->set_link_check([&context](std::string_view place) {
                constexpr std::string_view ROOT = "assets";
                const auto *project = context.project();
                if (project == nullptr || !place.starts_with(ROOT)) {
                    return true;
                }
                place.remove_prefix(std::min(ROOT.size() + 1, place.size()));
                const auto file = project->assets_directory() / support::path_from_utf8(place);
                return core::vfs::native_kind_of(file).has_value();
            });
        }
        // By index, never by iterator: a panel may open another one while it draws (open_panel appends).
        for (usize index = 0; index < mInstances.size(); ++index) {
            syncText();     // an earlier panel can open another scene
            draw_panel(context, mInstances[index]);
            if (context.viewed_prefab()) {
                break;      // finish the level frame, then draw all of the new document together
            }
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (inspector && !inspector->mPriorityList.empty()) {
            if (show_panel("priority_list")) {
                auto *list = dynamic_cast<priorities::priority_list *>(find_panel("priority_list"));
                if (list) {
                    list->show(inspector->mPriorityList, context.selection().primary());
                }
            }
            inspector->mPriorityList.clear();
        }
        if (auto *list = dynamic_cast<priorities::priority_list *>(find_panel("priority_list"))) {
            const auto target = list->take_target();
            if (target && context.has_scene() && target->entity == context.selection().primary() &&
              show_panel("inspector")) {
                if (auto *panel = dynamic_cast<inspector_panel *>(find_panel("inspector"))) {
                    panel->reveal_pin(*target);
                }
            }
        }
#endif
        // Opening the Inspector or Assets can append a panel. Handle the requests after drawing all current panels.
        if (auto *tree = dynamic_cast<hierarchy_panel *>(find_panel("hierarchy")); tree && tree->mInspectScene) {
            tree->mInspectScene = false;
            if (context.has_scene() && context.selection().scene_selected()) {
                (void) show_panel("inspector");
            }
        }
        const auto file = mAssetPicker->end();
        if (!file.is_null() && show_panel(asset_browser_panel::REGISTRY_NAME)) {
            auto *browser = dynamic_cast<asset_browser_panel *>(find_panel(asset_browser_panel::REGISTRY_NAME));
            if (browser != nullptr) {
                browser->reveal_file(context, file);
            }
        }
        // A click on a file's name, also one in a prompt, which stays open. The focus would close it, so there the
        // panel comes forward without.
        if (auto *kit = kit::current(); kit != nullptr) {
            if (kit->edits().holds_value()) {
                mValueMoment = context.moment();
                context.set_value_drag(true);
            }
            const auto link = kit->take_link();
            constexpr auto name = asset_browser_panel::REGISTRY_NAME;
            if (!link.empty() && (kit::any_modal_open() ? bring_forward(name) : show_panel(name))) {
                auto *browser = dynamic_cast<asset_browser_panel *>(find_panel(name));
                if (browser != nullptr) {
                    browser->reveal_path(context, link);
                }
            }
        }
        if (dropOffered && !withdraw_dropped_files()) {
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", DROP_NOT_TAKEN_LINE);
        }
        if (inspector != nullptr && !inspector->mObjects.reveal.empty() && context.has_scene()) {
            const auto &objects = inspector->mObjects;
            const auto target = core::uuid::parse(objects.reveal);
            const auto now = context.moment();
            if (target && now.generation == objects.scene && now.playStateChanges == objects.play &&
                !context.scene().find_guid(*target).is_null() && show_panel("hierarchy")) {
                context.selection().set(std::span<const core::uuid>(&*target, 1));
                context.selection().rebuild(context.scene());
                reveal_created(context);
            }
        }
        auto *viewport = dynamic_cast<viewport_panel *>(find_panel("viewport"));
        if (viewport != nullptr && viewport->mRequestReveal && context.moment() == viewport->mMenuMoment) {
            reveal_created(context);
        }
        // A scene the Assets panel opened goes through the unsaved-changes question, as File > Open scene does.
        if (!context.viewed_prefab()) {
            take_asset_scene_request(context);
            handle_global_shortcuts(context, modalAtStart);
        }
        // A Scene menu or F2 can request the Hierarchy even when its tab is hidden or closed. Open it after the
        // panel loop to avoid extending the list under a drawing panel or retaining a pointer to another tab.
        if (viewport != nullptr && viewport->mRequestRename) {
            viewport->mRequestRename = false;
            if (context.has_scene() && viewport->mMenuMoment == context.moment() && show_panel("hierarchy")) {
                if (auto *tree = dynamic_cast<hierarchy_panel *>(find_panel("hierarchy"))) {
                    const auto target = context.scene().find_guid(viewport->mMenuTarget);
                    tree->begin_rename(context, target);
                }
            }
        }
        take_asset_properties_request();
        // A Persist row that selected its entity brings the Inspector forward and sends it to the pin (editor UX round
        // 2, item 16); a new pin brings the Persist panel forward without the focus.
        take_persist_go_to();
        take_console_goal(context);
        front_persist_on_pin(context);
        // The Window menu's hides once the panels drew: a panel hidden before its window began would leave ImGui a
        // tab in its node's bar this frame with nothing to decorate it (a blank tab over an empty node).
        hide_requested_panels();
        // After a build of the default layout, its front tabs once the panels' windows have docked (the nodes lay
        // their bars out from this in the next frame); then a panel bring_forward() asked for.
        settle_default_tabs();
        settle_front_panel();
        // After the panels: their begins saw this frame's right click, and the menu acts on what they drew.
        draw_tab_menu(context);
        track_open_states();
        draw_save_as_modal(context);
        draw_dialogs(context);
        draw_trust_prompt(context);
        draw_script_move_prompt(context);
        draw_unrecorded_prompt(context);
        draw_layout_dialog();
        draw_import_wait(context);
        draw_script_wait(context);
        draw_recovery(context);
        draw_prompts();
        report_failed_open(context);
        // Last, over everything ImGui drew in the tab bars this frame (3.16.8).
        paint_dock_chrome();
        // Then, with this frame decorated, the tabs of the panels hidden in it leave their bars, so the next frame
        // lays the bars out without them.
        retire_closed_tabs();
        // A rebuilt default is written at once; anything else when ImGui says the layout changed (after
        // io.IniSavingRate seconds, so a dragged splitter is written once, not every frame).
        if (!context.viewed_prefab() && (built || layout_save_due())) {
            save_layout_now(context);
        }
        ++mFramesDrawn;
    }

    void editor_workspace::take_persist_go_to() {
        persist_panel *persist = dynamic_cast<persist_panel *>(find_panel(PERSIST_PANEL));
        if (persist == nullptr) {
            return;
        }
        const std::optional<persist_entry> pin = persist->take_go_to_request();
        if (!pin.has_value()) {
            return;
        }
        // The Inspector takes the focus as it next begins (show_panel), which shows its tab, and scrolls to what the
        // pin keeps and lights it as it next draws (04b 3.16.11, phase 3).
        if (!show_panel(persist_panel::INSPECTOR_PANEL)) {
            return;
        }
        editor_panel *found = find_panel(persist_panel::INSPECTOR_PANEL);
        if (inspector_panel *inspector = dynamic_cast<inspector_panel *>(found); inspector != nullptr) {
            inspector->reveal_pin(*pin);
        }
    }

    void editor_workspace::front_persist_on_pin(editor_context &context) {
        // Only a pin that adds an entry counts (inspector pins, Alt+click, entity pins, protocol play.persist); pins
        // made before this workspace drew are adopted, never shown for.
        const u64 added = context.play().pins_added();
        if (!mPinsAdopted) {
            mPinsAdopted = true;
            mPinsSeen = added;
            return;
        }
        if (added == mPinsSeen) {
            return;
        }
        const bool grew = added > mPinsSeen;
        mPinsSeen = added;
        if (grew && !context.play().is_editing()) {
            (void) bring_forward(PERSIST_PANEL);
        }
    }

    usize editor_workspace::open_panel_count() const noexcept {
        return static_cast<usize>(std::count_if(mInstances.begin(), mInstances.end(), [](const panel_instance &entry) {
            return entry.panel->is_open();
        }));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Project trust (D27)

    bool editor_workspace::answer_trust_prompt(editor_context &context, bool trust) {
        if (!context.trust_prompt().has_value()) {
            return false;
        }
        if (!trust) {
            context.dismiss_trust_prompt();
            mConfirmedRename.reset();
            mTrustPromptError.clear();
            return true;
        }
        if (trust_answer_waits()) {
            // Nothing is recorded; the trust question stays up.
            return false;
        }
        if (const auto rename = context.rename_prompt()) {
            if (rename != mConfirmedRename.lock()) {
                return false;
            }
            const auto checked = rename->verify();
            project_trust *answers = context.trust();
            if (!checked.has_value() || answers == nullptr || !context.play().is_editing()) {
                context.dismiss_trust_prompt();
                mConfirmedRename.reset();
                mTrustPromptError.clear();
                show_message(
                  checked.has_value() ? "Open the project again in Edit mode." : checked.get_error().message()
                );
                return false;
            }
            const auto folder = rename->source.parent_path();
            if (!answers->is_trusted(folder)) {
                const auto saved = answers->trust(folder, true, "editor");
                if (!saved.has_value()) {
                    mTrustPromptError = support::failure_text(
                      "Couldn't trust this project.", saved.get_error().message()
                    );
                    return false;
                }
            }
            context.dismiss_trust_prompt();
            mConfirmedRename.reset();
            mTrustPromptError.clear();
            pending_action action(pending_kind::OPEN_PROJECT);
            action.path = support::utf8_from_path(rename->target);
            action.rename = rename;
            const auto opened = guard_action(context, std::move(action));
            if (!opened.has_value()) {
                show_message(opened.get_error().message());
            }
            return opened.has_value();
        }
        const std::string path = support::utf8_from_path(*context.trust_prompt());
        const core::result<core::json::document> trusted = support::run_command(
          context,
          "project.trust",
          core::json::object({{"path", path}})
        );
        if (!trusted.has_value()) {
            mTrustPromptError = support::failure_text("Couldn't trust this project.", trusted.get_error().message());
            return false;
        }
        // project.trust closed the question. The open is a command like any other: a refusal (the editor is
        // playing) is logged, and the answer that was given stands.
        mTrustPromptError.clear();
        if (!context.play().is_editing()) {
            return support::run_command(context, "project.open", core::json::object({{"path", path}})).has_value();
        }
        // While editing it goes through the unsaved-changes prompt, as File > Open project does (code sweep F103): a
        // scene with unsaved changes is asked about first and the open follows the answer.
        pending_action action(pending_kind::OPEN_PROJECT);
        action.path = path;
        return guard_action(context, std::move(action)).has_value();
    }

    bool editor_workspace::answer_trust_prompt_in_safe_mode(editor_context &context) {
        if (!context.trust_prompt().has_value() || trust_answer_waits()) {
            return false;
        }
        const auto rename = context.rename_prompt();
        if (rename != nullptr && rename != mConfirmedRename.lock()) {
            // The new file name is agreed to first, as for Trust and Open.
            return false;
        }
        pending_action action(pending_kind::OPEN_PROJECT);
        action.path = support::utf8_from_path(rename != nullptr ? rename->target : *context.trust_prompt());
        action.rename = rename;
        action.mode = project_open_mode::SAFE_MODE;
        const core::result<void> checked = rename != nullptr ? rename->verify() : core::result<void>::success();
        context.dismiss_trust_prompt();
        mConfirmedRename.reset();
        mTrustPromptError.clear();
        if (!checked.has_value() || !context.play().is_editing()) {
            show_message(checked.has_value() ? "Open the project again in Edit mode." : checked.get_error().message());
            return false;
        }
        // Any scene with unsaved changes is asked about first, as for Trust and Open.
        const core::result<void> opened = guard_action(context, std::move(action));
        if (!opened.has_value()) {
            show_message(opened.get_error().message());
        }
        return opened.has_value();
    }

    void editor_workspace::trust_and_reload(editor_context &context) {
        const engine::project *project = context.project();
        if (project == nullptr || !context.safe_mode() || mPending.has_value() || mSaveAsPending) {
            return;
        }
        pending_action action(pending_kind::OPEN_PROJECT);
        action.path = support::utf8_from_path(project->file_path());
        action.trustsFirst = true;
        const core::result<void> opened = guard_action(context, std::move(action));
        if (!opened.has_value()) {
            show_message(opened.get_error().message());
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    bool editor_workspace::trust_answer_waits() {
        if (!mPending.has_value() && !mSaveAsPending) {
            return false;
        }
        // A question (or Save scene as) holds another action, such as a Quit: the open would take its place and drop
        // it without a word.
        if (export_question_pending()) {
            mTrustPromptError = "Answer the question about the export first, or choose Cancel.";
        } else if (import_question_pending()) {
            mTrustPromptError = "Answer the question about import settings first, or choose Cancel.";
        } else {
            mTrustPromptError = "Answer the question about the open scene first, or choose Cancel.";
        }
        return true;
    }

    void editor_workspace::paint_dock_chrome() {
        // Every panel's chrome, closed ones too: the chrome paints those begun this frame, a panel the tab's context
        // menu closed after its window began among them (its tab leaves the bar once this frame is painted,
        // retire_closed_tabs). The list keeps its memory.
        mDrawnChromes.clear();
        for (const panel_instance &entry : mInstances) {
            mDrawnChromes.push_back(&entry.panel->chrome());
        }
        mDockChrome.paint(mDrawnChromes);
    }

    void editor_workspace::draw_tab_menu(editor_context &context) {
        if (kit::current() == nullptr) {
            // The menu is the kit's: a workspace drawn without a kit context (a test's) has none.
            return;
        }
        // A stock ImGui widget in the menu would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // A right click on a tab, a header or a loose panel's title bar this frame opens that panel's menu at the
        // pointer; a begin of an earlier frame says nothing about this one.
        const u64 frame = imgui_frame();
        for (const panel_instance &entry : mInstances) {
            const kit::panel_chrome &chrome = entry.panel->chrome();
            if (!entry.panel->is_open() || chrome.frame() != frame || !chrome.tab_menu_requested()) {
                continue;
            }
            mTabMenuPanel = entry.name;
            mTabMenuAnchor = kit::rect{chrome.tab_menu_at(), chrome.tab_menu_at()};
            kit::open_popup(TAB_MENU_KEY);
        }

        const kit::popup_menu menu(TAB_MENU_KEY, {.anchor = mTabMenuAnchor});
        if (!menu.open()) {
            return;
        }
        editor_panel *panel = find_panel(mTabMenuPanel);
        if (panel == nullptr || !panel->is_open()) {
            // Its panel went meanwhile (the Window menu hid it, its module left): the menu goes with it.
            kit::close_current_popup();
            return;
        }
        const kit::panel_chrome &chrome = panel->chrome();
        if (kit::menu_item(CLOSE_ITEM, {.label = "Close"})) {
            panel->set_open(false);
        }
        if (kit::menu_item(CLOSE_OTHERS_ITEM, {.label = "Close others", .enabled = others_in_node(*panel) > 0})) {
            close_others(*panel);
        }
        if (kit::menu_item(UNDOCK_ITEM, {.label = "Undock", .enabled = chrome.can_undock()})) {
            (void) mDockChrome.undock(chrome);
        }
        kit::menu_separator();
        // Keep the keyboard on Close when any panel's menu opens, including Game's.
        if (auto *game = dynamic_cast<game_panel *>(panel)) {
            const bool show = context.user_settings().showOnPlay;
            if (kit::menu_item("game_show_on_play", {.label = "Show on Play", .checked = show})) {
                game->toggle_show_on_play(context);
            }
            if (kit::menu_item("game_preview_menu", {.label = "Game Preview"})) {
                (void) show_panel("game");
                game->request_previews();
            }
            kit::menu_separator();
        }
        // Without a project there is no layout to reset (the start screen's Themes panel).
        if (kit::menu_item(RESET_LAYOUT_ITEM, {.label = "Reset layout", .enabled = context.has_project()})) {
            request_layout_reset();
        }
    }

    void editor_workspace::draw_recovery(editor_context &context) {
        constexpr std::string_view KEY = "scene-recovery";
        auto *autosave = scene_autosave::get(context);
        if (autosave) {
            autosave->set_dragging(kit::mouse_dragging(kit::mouse_button::LEFT));
        }
        const auto discardCopy = [this, &context] {
            auto *waiting = scene_autosave::get(context);
            const auto discarded = waiting->discard_copy();
            if (!discarded) {
                // Kept for the next start, as Later does.
                waiting->later();
                show_message(discarded.get_error().message());
            }
            mRecovery.reset();
            return true;
        };
        if (!mRecovery) {
            const auto *copy = autosave ? autosave->offer() : nullptr;
            const bool ready = copy && !mPending && !mSaveAsPending && mDialog == dialog_kind::NONE &&
              !asks_person(context) && !context.rename_prompt() && !assets_importing() &&
              !context.imports().running() && !context.imports().has_waiting_action() &&
              !context.script_compile_pending() && context.play().is_editing() && !context.viewed_prefab() &&
              (copy->prefab || !context.scene_dirty()) &&
              !context.undo().has_transaction(0) && !context.engine().is_quit_requested() &&
              (!context.host() || !context.host()->has_pending_project_open()) &&
              context.pending_import_files().empty() && context.pending_list_question().empty() &&
              !kit::any_popup_open();
            if (!ready) {
                return;
            }
            mRecovery = std::make_unique<prompts::recovery>();
            mRecovery->files = {{
              .path = copy->path.empty() ? copy->name : copy->path,
              .time = copy->local_time(),
              .size = scene_autosave::size_text(context, *copy)
            }};
            mRecoveryError.clear();
            const auto openCopy = [this, &context] {
                const auto opened = scene_autosave::get(context)->open_copy(context);
                mRecoveryError = opened ? std::string() : opened.get_error().message();
                return opened.has_value();
            };
            if (!copy->prefab && autosave->untouched(context)) {
                // The scene comes back first, as unsaved changes. Its file stays as it is until the next save.
                (void) openCopy();
            } else {
                // The person has worked on a scene since the project opened. Only their answer may replace it.
                mRecovery->keep = [this, openCopy] {
                    if (!openCopy()) {
                        return false;
                    }
                    mRecovery.reset();
                    return true;
                };
                mRecovery->discard = discardCopy;
            }
            mRecoveryScene = context.moment().generation;
            kit::open_popup(KEY);
        }
        if (mRecoverySaving && !mSaveAsPending) {
            // Save Scene As was cancelled, so the question comes back.
            mRecoverySaving = false;
            kit::open_popup(KEY);
        }
        const kit::stock_canary_scope canary;
        const bool failed = !mRecoveryError.empty();
        const bool shown = mRecoverySaving || kit::is_popup_open(KEY);
        if (!shown || !autosave || (!failed && context.moment().generation != mRecoveryScene)) {
            // Another scene was opened meanwhile, so there is nothing left to decide.
            prompt::close(KEY);
            if (std::exchange(mRecoverySaving, false)) {
                mSaveAsPending = false;
            }
            mRecovery.reset();
            return;
        }
        if (mRecoverySaving) {
            return;
        }
        const auto later = [&] {
            autosave->later();
            mRecovery.reset();
            return true;
        };
        const auto &file = mRecovery->files.front();
        if (failed) {
            prompt question("File Recovery", icons::FAILED);
            string_builder line("The unsaved changes to ");
            if (const auto *copy = autosave->offer(); copy != nullptr && copy->path.empty()) {
                // A scene that was never saved has only its name.
                line.append_name(copy->name.empty() ? "Untitled" : copy->name, icons::SCENE);
            } else {
                line.append_asset_ref(file.path);
            }
            question.add_text_line(std::move(line.append(" could not be opened.")));
            question.add_text_line(support::message_line(mRecoveryError));
            question.add_button("Discard", button_look::DESTRUCTIVE, discardCopy);
            question.add_button("Later", button_look::PLAIN, later);
            question.draw(KEY);
            return;
        }
        auto request = *mRecovery;
        request.saveAs = [&] {
            mRecoverySaving = true;
            open_save_as(context, recovered_path(context, file.path), true);
            return true;
        };
        if (request.keep) {
            if (const auto *copy = autosave->offer(); copy && copy->prefab) {
                request.allowSaveAs = false;
            }
            // The copy still waits and brought its answers.
            request.later = later;
            prompts::recovery_prompt(std::move(request)).draw(KEY);
            return;
        }
        request.keep = [&] {
            mRecovery.reset();
            return true;
        };
        const auto openSaved = [&] {
            const auto saved = autosave->original();
            return saved.empty() || !context.filesystem().exists(saved) ?
              support::run_status(context, "scene.new", core::json::object({{"name", "Untitled"}, {"discard", true}})) :
              support::run_status(context, "scene.open", core::json::object({{"path", saved}, {"discard", true}}));
        };
        const auto finish = [&](const core::result<void> &answer) {
            if (!answer) {
                // The recovered scene is still open, and so is the question.
                mRecovery->problem = answer.get_error().message();
                return false;
            }
            mRecovery.reset();
            return true;
        };
        request.discard = [&] {
            const auto possible = scene_autosave::can_replace_scene(context);
            return finish(possible.has_value() ? openSaved() : possible);
        };
        request.later = [&] {
            // The saved scene comes back as after Discard, but the copy stays.
            return finish(autosave->leave_copy(context, openSaved));
        };
        prompts::recovery_prompt(std::move(request)).draw(KEY);
    }

    void editor_workspace::show(prompt question) {
        mPrompts.push_back(std::make_unique<prompt>(std::move(question)));
    }

    void editor_workspace::draw_prompts() {
        constexpr std::string_view KEY = "prompt";
        if (mPrompts.empty()) {
            return;
        }
        const kit::stock_canary_scope canary;
        if (!std::exchange(mPromptShown, true)) {
            if (kit::any_popup_open()) {
                mPromptShown = false;
                return;
            }
            kit::open_popup(KEY);
        }
        if (!kit::is_popup_open(KEY)) {
            // Another popup took its place. It comes back after that one, since nobody has answered it.
            mPromptShown = false;
            return;
        }
        kit::modal_dialog dialog(KEY);
        if (dialog.open() && mPrompts.front()->draw(dialog)) {
            dialog.close();
            mPrompts.erase(mPrompts.begin());
            mPromptShown = false;
        }
    }

    void editor_workspace::report_failed_open(editor_context &context) {
        // The project opens after the frame, and a new workspace comes with it. One that failed leaves its reason with
        // the host, and either this workspace or a new one for the project from before.
        const auto *host = context.host();
        const bool switching = host != nullptr && host->has_pending_project_open();
        if (!std::exchange(mSwitching, switching) || switching || host == nullptr) {
            return;
        }
        const auto &problem = host->startup_problem();
        // The start screen has a place of its own for it.
        if (problem.empty() || (!context.has_project() && mStartScreen.open_problem() == problem)) {
            return;
        }
        prompt message("Something Went Wrong", icons::FAILED);
        message.add_text_line(problem);
        message.add_button("Close", button_look::PRIMARY);
        show(std::move(message));
    }

    void editor_workspace::draw_trust_prompt(editor_context &context) {
        // A stock ImGui widget in the dialog would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // Trust and open cannot replace an action already held for an answer (answer_trust_prompt). Opening its
        // popup at this level would dismiss that action's own question, including Save scene as. A project switch
        // asks for trust before holding an action, or after releasing it to perform().
        const bool asked = context.trust_prompt().has_value() && !mPending.has_value() && !mSaveAsPending;
        if (asked && !kit::is_popup_open(TRUST_DIALOG_KEY)) {
            kit::open_popup(TRUST_DIALOG_KEY);
        }
        if (!kit::is_popup_open(TRUST_DIALOG_KEY)) {
            return;
        }
        const auto rename = context.rename_prompt();
        const bool askRename = rename && rename != mConfirmedRename.lock();
        kit::modal_dialog dialog(TRUST_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!asked) {
            // Answered from elsewhere, or deferred until the held action has its answer.
            dialog.close();
            return;
        }
        const project_trust *trust = context.trust();
        if (askRename) {
            prompt question("Project Update");
            string_builder line("The project file will be renamed to ");
            line.append_strong(support::utf8_from_path(rename->target.filename()));
            question.add_text_line(std::move(line.append(". Older editors can't open it.")));
            question.add_button("Open", button_look::PRIMARY, [&] {
                mConfirmedRename = rename;
                dialog.close();
                if (trust != nullptr && trust->is_trusted(rename->source.parent_path())) {
                    (void) answer_trust_prompt(context, true);
                }
                return false;
            });
            question.add_button("Cancel", button_look::PLAIN, [&] { (void) answer_trust_prompt(context, false); });
            if (question.draw(dialog)) {
                dialog.close();
            }
            return;
        }
        const auto &asks = *context.trust_prompt();
        const bool namesFile = asks.extension() == engine::PROJECT_EXTENSION || asks.extension() == ".json";
        const std::string path = support::native_path_text(namesFile ? asks.parent_path() : asks);
        prompt question("Trust This Project", icons::IMPORTANT);
        string_builder line("The project in ");
        line.append_strong(path).append(" can run any code on your computer.");
        question.add_text_line(std::move(line));
        question.add_text_line("Only open it if you know where it comes from.");
        question.add_problem(mTrustPromptError);
        question.set_enter_presses(false);
        question.add_button("Open in Safe Mode", button_look::PRIMARY, [&] {
            (void) answer_trust_prompt_in_safe_mode(context);
        });
        question.add_button("Trust and Open", button_look::PLAIN, [&] { (void) answer_trust_prompt(context, true); });
        question.add_button("Cancel", button_look::PLAIN, [&] { (void) answer_trust_prompt(context, false); });
        (void) question.draw(dialog);
        if (!context.trust_prompt().has_value()) {
            dialog.close();
        }
    }

    void editor_workspace::draw_layout_dialog() {
        auto &state = *mLayouts;
        if (state.action == layout_action::NONE || state.action == layout_action::USE) {
            return;
        }
        if (state.action == layout_action::UPDATE) {
            state.action = layout_action::NONE;
            const auto updated = state.library.update(state.target, capture_layout());
            if (!updated) {
                show_message(updated.get_error().message());
                return;
            }
            state.active = state.target;
            mark_layout_changed();
            return;
        }
        constexpr std::string_view KEY = "own_layout";
        const kit::stock_canary_scope canary;
        if (!kit::any_popup_open()) {
            kit::open_popup(KEY);
        }
        if (!kit::is_popup_open(KEY)) {
            return;
        }
        kit::modal_dialog dialog(KEY);
        if (!dialog.open()) {
            return;
        }
        const bool saving = state.action == layout_action::SAVE;
        const bool removing = state.action == layout_action::REMOVE;
        const auto apply = [&] {
            const auto result = saving ? state.library.save(state.field, capture_layout()) :
              removing ? state.library.remove(state.target) : state.library.rename(state.target, state.field);
            if (!support::succeeded(result, state.error)) {
                return false;
            }
            if (saving) {
                state.active = state.library.entries().back().id;
            } else if (removing && state.active == state.target) {
                state.active = "custom";
            }
            mark_layout_changed();
            return true;
        };
        prompt question(saving ? "Save Layout" : "Rename Layout");
        if (removing) {
            question = prompts::delete_prompt({
              .subject = prompt_subject::LAYOUT, .names = {state.field}, .permanent = true, .confirm = apply
            });
            question.add_text_line("Your panels stay where they are now.");
        } else {
            question.add_text_field("Name", state.field, [&](std::string_view text) { state.field = text; });
            question.add_button(saving ? "Save" : "Rename", button_look::PRIMARY, apply);
            question.add_button("Cancel");
        }
        question.add_problem(state.error);
        if (!question.draw(dialog)) {
            return;
        }
        state.action = layout_action::NONE;
        dialog.close();
    }

    bool editor_workspace::asks_person(const editor_context &context) noexcept {
        return context.trust_prompt().has_value() || context.unrecorded_prompt().has_value() ||
          context.script_move_prompt() != nullptr;
    }

    void editor_workspace::reveal_created(editor_context &context) {
        if (context.editing_prefab() && mPrefabScreen) {
            mPrefabScreen->reveal_created(context);
            return;
        }
        if (context.has_scene() && !context.selection().empty()) {
            if (auto *tree = dynamic_cast<hierarchy_panel *>(find_panel("hierarchy"))) {
                tree->reveal_created(context);
            }
        }
    }

    void editor_workspace::draw_unrecorded_prompt(editor_context &context) {
        if (!context.unrecorded_prompt()) {
            mUnrecordedImport.reset();
        }
        // A stock ImGui widget in the dialog would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // Two dialogs at this level would close each other every frame, so the trust question goes first; and a drop's
        // import keeps its progress and its Cancel until it is done.
        // So does a Quit or another action that is held for an answer of its own: replacing its question would drop it.
        const bool isDue = context.unrecorded_prompt().has_value() && !context.trust_prompt().has_value() &&
          context.script_move_prompt() == nullptr && !assets_importing() && !mPending.has_value() && !mSaveAsPending;
        if (isDue && !kit::is_popup_open(UNRECORDED_DIALOG_KEY)) {
            kit::open_popup(UNRECORDED_DIALOG_KEY);
        }
        if (!kit::is_popup_open(UNRECORDED_DIALOG_KEY)) {
            return;
        }
        kit::modal_dialog dialog(UNRECORDED_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!isDue) {
            // Another project was opened, and the change it asked about went with the old one; or it waits.
            dialog.close();
            return;
        }
        const unrecorded_request &asked = *context.unrecorded_prompt();
        // The change it is about, whole: a label is as wide as its text, so a long path widens the dialog.
        std::string_view action = asked.label;
        std::string_view name = {};
        if (const auto quote = action.find(" '"); quote != std::string_view::npos && action.ends_with("'")) {
            name = action.substr(quote + 2, action.size() - quote - 3);
            action = action.substr(0, quote);
        }
        prompt question(asked.deletes ? "Permanently Delete" : "Continue Without Undo", icons::IMPORTANT);
        string_builder line = {};
        constexpr std::string_view DELETING = "Delete";
        if (asked.deletes && action.starts_with(DELETING)) {
            line.append("Deleting").append(action.substr(DELETING.size()));
        } else {
            line.append("The change ").append_strong(action);
        }
        // Only an asset is named by its path. The rest are entities, modules, or scripts, which no link leads to.
        if (name.starts_with("assets://")) {
            line.append(" ").append_asset_ref(name, action.ends_with("folder") ? icons::FOLDER : icons::of_asset(name));
        } else if (!name.empty()) {
            line.append(" ").append_strong(name);
        }
        question.add_text_line(std::move(line.append(" can't be undone. It also clears your undo history.")));
        if (asked.neededBytes != 0) {
            question.begin_content_box();
            question.add_label_line("Needs", core::str::format_short_bytes(asked.neededBytes));
            question.add_label_line("Your Limit", core::str::format_short_bytes(asked.limitBytes));
            question.end_content_box();
        }
        if (!asked.neededSizeMib) {
            question.add_text_line(asked.reason);
        }
        if (!asked.deletes) {
            question.add_checkbox(
              "Don't Ask Again",
              mUnrecordedUnasked,
              [&](bool checked) { mUnrecordedUnasked = checked; },
              "Changes this large will run without undo. Deleting still asks. Turn the question back on in Preferences."
            );
        }
        bool confirmed = false;
        const auto dismiss = [&] {
            mUnrecordedUnasked = false;
            mUnrecordedImport.reset();
            context.dismiss_unrecorded_prompt();
        };
        question.add_button(asked.deletes ? "Delete" : "Continue", button_look::DESTRUCTIVE, [&] { confirmed = true; });
        if (asked.neededSizeMib) {
            question.add_button("Change Limit...", button_look::PLAIN, [&, needed = asked.neededSizeMib] {
                if (show_panel(preferences_panel::REGISTRY_NAME)) {
                    if (auto *panel = dynamic_cast<preferences_panel *>(find_panel(preferences_panel::REGISTRY_NAME))) {
                        panel->ask_for_undo_size(static_cast<u32>(needed));
                    }
                }
                dismiss();
            });
        }
        question.add_button("Cancel", button_look::PLAIN, dismiss);
        if (!question.draw(dialog)) {
            return;
        }
        if (!confirmed) {
            dialog.close();
            return;
        }
        dialog.close();
        mUnrecordedLabel = asked.label;
        std::optional<protocol_request> request = context.take_unrecorded_prompt();
        if (request && !recheck_import(context, *request)) {
            mUnrecordedUnasked = false;
            return;
        }
        if (std::exchange(mUnrecordedUnasked, false)) {
            support::fire_command(context, "editor.preferences.set", core::json::object({{"warnUnrecorded", false}}));
        }
        if (request.has_value()) {
            // A new one each time: an earlier request may still wait for its answer.
            mUnrecordedRequest = std::make_unique<support::tracked_command>();
            mUnrecordedDuplicate = request->command == "entity.duplicate";
            (void) mUnrecordedRequest->start(context, *std::move(request));
        }
    }

    void editor_workspace::draw_import_wait(editor_context &context) {
        // A stock ImGui widget in the dialog would show the canary (3.16.7): it is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        background_imports &imports = context.imports();
        if (asks_person(context)) {
            // Nothing starts behind a question the person has not answered.
            imports.cancel_wait();
        }
        const std::optional<import_wait_status> wait = imports.shown_wait();
        // Opened over another dialog it would close that one: it waits until that is answered.
        if (wait.has_value() && !kit::any_popup_open()) {
            kit::open_popup(IMPORT_WAIT_KEY);
        }
        if (!kit::is_popup_open(IMPORT_WAIT_KEY)) {
            return;
        }
        kit::modal_dialog dialog(IMPORT_WAIT_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!wait.has_value()) {
            // The imports are there and the action was carried out, or it was dropped.
            dialog.close();
            return;
        }
        prompt question("Importing Assets");
        if (const auto source = imports.large_source(); !source.empty()) {
            question.add_text_line(source);
        }
        question.add_progress(wait->done, wait->total);
        question.add_button("Cancel", button_look::PLAIN, [&] { imports.cancel_wait(); });
        if (question.draw(dialog)) {
            dialog.close();
        }
    }

    void editor_workspace::draw_script_wait(editor_context &context) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        constexpr std::string_view SCRIPT_WAIT_KEY = "script_wait";     // its key: only this build has the dialog
        const kit::stock_canary_scope canary;
        script_build *scripts = context.scripts();
        if (scripts == nullptr) {
            return;
        }
        if (asks_person(context)) {
            // Nothing starts behind a question the person has not answered.
            scripts->cancel_play();
        }
        const std::optional<usize> wait = scripts->shown_play_wait();
        if (wait.has_value() && !kit::any_popup_open()) {
            kit::open_popup(SCRIPT_WAIT_KEY);
        }
        if (!kit::is_popup_open(SCRIPT_WAIT_KEY)) {
            return;
        }
        kit::modal_dialog dialog(SCRIPT_WAIT_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!wait.has_value()) {
            // Play started, or the build failed.
            dialog.close();
            return;
        }
        prompt question("Compiling Scripts");
        question.add_text_line(std::format("{} script{}", *wait, *wait == 1 ? "" : "s"));
        question.add_progress();
        question.add_button("Cancel", button_look::PLAIN, [&] { scripts->cancel_play(); });
        if (question.draw(dialog)) {
            dialog.close();
        }
#else
        (void) context;
#endif
    }

    void editor_workspace::hide_requested_panels() {
        for (const std::string &name : mPanelsToHide) {
            if (editor_panel *panel = find_panel(name); panel != nullptr) {
                panel->set_open(false);
            }
        }
        mPanelsToHide.clear();
    }

    void editor_workspace::retire_closed_tabs() {
        // Each hidden panel's tab leaves its node's bar (dock_chrome::close); one already out of its node is left as
        // it is.
        for (const panel_instance &entry : mInstances) {
            if (!entry.panel->is_open()) {
                (void) mDockChrome.close(entry.panel->chrome());
            }
        }
    }

    void editor_workspace::close_others(const editor_panel &panel) {
        const u32 node = panel.chrome().dock_node();
        const u64 frame = panel.chrome().frame();
        if (node == 0) {
            return;
        }
        for (panel_instance &entry : mInstances) {
            const kit::panel_chrome &chrome = entry.panel->chrome();
            if (entry.panel.get() != &panel && chrome.frame() == frame && chrome.dock_node() == node) {
                entry.panel->set_open(false);
            }
        }
    }

    usize editor_workspace::others_in_node(const editor_panel &panel) const noexcept {
        // The open panels begun in the same frame in the same node: a closed panel's chrome keeps the node it had.
        const u32 node = panel.chrome().dock_node();
        const u64 frame = panel.chrome().frame();
        if (node == 0) {
            return 0;
        }
        usize others = 0;
        for (const panel_instance &entry : mInstances) {
            const kit::panel_chrome &chrome = entry.panel->chrome();
            const bool shares = chrome.frame() == frame && chrome.dock_node() == node;
            others += entry.panel.get() != &panel && entry.panel->is_open() && shares ? 1u : 0u;
        }
        return others;
    }

    void editor_workspace::track_open_states() {
        // ImGui's own settings do not know whether a window is open; the workspace's section of the layout file does,
        // so a panel shown or hidden (the Window menu, the tab's context menu) marks the layout for saving.
        for (panel_instance &entry : mInstances) {
            const bool open = entry.panel->is_open();
            if (open != entry.lastOpen) {
                entry.lastOpen = open;
                const panel_descriptor *descriptor = mPanels.find(entry.name);
                if (descriptor == nullptr || !descriptor->window) {
                    mark_layout_changed();
                }
            }
        }
    }

    void editor_workspace::remove_module_panels() {
        for (usize index = mPanels.size(); index > 0; --index) {
            const panel_descriptor &descriptor = mPanels.descriptors()[index - 1];
            if (descriptor.owner == BUILTIN_OWNER) {
                continue;
            }
            const std::string name = descriptor.name;
            // Kept for the module's next load and for the layout file, which writes the panels of modules that are
            // not loaded from here.
            const editor_panel *panel = find_panel(name);
            remember_open_state(name, panel != nullptr && panel->is_open());
            (void) close_panel(name);
            (void) mPanels.remove(name);
        }
    }

    void editor_workspace::remember_open_state(std::string_view name, bool open) {
        for (std::pair<std::string, bool> &entry : mSavedOpenStates) {
            if (entry.first == name) {
                entry.second = open;
                return;
            }
        }
        mSavedOpenStates.emplace_back(std::string(name), open);
    }

    gizmo_controller *editor_workspace::scene_gizmo() noexcept {
        viewport_panel *scene = dynamic_cast<viewport_panel *>(find_panel("viewport"));
        return scene != nullptr ? &scene->gizmo() : nullptr;
    }

    bool editor_workspace::saved_open_state(std::string_view name, bool &outOpen) const noexcept {
        for (const std::pair<std::string, bool> &entry : mSavedOpenStates) {
            if (entry.first == name) {
                outOpen = entry.second;
                return true;
            }
        }
        return false;
    }
}
