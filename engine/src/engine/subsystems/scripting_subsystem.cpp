#include "engine/subsystems/scripting_subsystem.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING

#include "engine/module_consumers/scripting_module_consumer.h"
#include "engine/scripting_request.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"
#include "conjure/engine/ui_event_router.h"

#include "conjure/core/log.h"
#include "conjure/platform/input.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/script_assets.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_system.h"
#include "conjure/scripting/scripting_error.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// The one resolution of the SDK directory: the application's (the editor's script.compile builds against the
    /// same one), else managed/ beside the engine.
    /// </summary>
    [[nodiscard]] std::filesystem::path scripting_subsystem_managed_directory(
      const engine_context &context,
      const engine_services &services
    ) {
        return context.app != nullptr ? context.app->managed_directory() : services.engineDirectory / "managed";
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

scripting_subsystem::scripting_subsystem(engine_services &services) :
    mServices(&services) {}

scripting_subsystem::~scripting_subsystem() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::string_view scripting_subsystem::name() const noexcept {
    return "scripting";
}

core::result<void> scripting_subsystem::startup(engine_context &context) {
    const engine_config &config = *context.config;
    mInitialised = false;
    mFrameBlocksWritten = 0;

    // The project's scripts are assets whether they run or not: a run without scripting, or a machine without .NET,
    // would otherwise take them for files nothing reads.
    CONJURE_TRY(scripting::register_asset_types(mServices->assetManager->types(), mServices->importers));

    if (!config.scripting.enabled) {
        if (headless_holds_scripts_back(config, context.project)) {
            // The one case where "disabled" surprises: the project has scripts to run (it names a game assembly)
            // and the headless defaults hold them back (06 D12). Naming the flag saves a server or a smoke
            // test a silent run.
            CONJURE_LOG_INFO(
              LOG_ENGINE,
              "scripting: disabled; a headless run leaves the project's scripts off unless --scripting is given"
            );
        } else {
            CONJURE_LOG_INFO(LOG_ENGINE, "scripting: disabled by configuration");
        }
        return core::result<void>::success();
    }

    // Probed for the directory the host starts from: a self-contained export carries its own hostfxr there and
    // runs where no .NET is installed (code sweep A10-1).
    // Safe Mode takes the null host without looking for .NET: it runs no script and keeps the script components.
    bool useNullHost = config.scripting.useNullHost || !config.runsProjectCode;
    if (!useNullHost && !scripting::is_runtime_available(scripting_subsystem_managed_directory(context, *mServices))) {
        if (config.scripting.required) {
            return core::make_error(engine_error::SCRIPT_RUNTIME_NOT_FOUND, "no .NET runtime was found (hostfxr)");
        }
        if (!config.editor) {
            CONJURE_LOG_WARN(LOG_ENGINE, "scripting: no .NET runtime found; scripting disabled");
            return core::result<void>::success();
        }
        // The editor saves what it opened. Only a script runtime knows the script component, so without one a scene's
        // scripts would be raw text whose entity references go wrong with the next save. The null host runs no
        // script, but the component and its data stay right.
        CONJURE_LOG_WARN(LOG_ENGINE, "scripting: no .NET runtime found: scripts can't run");
        useNullHost = true;
    }

    const scripting::script_backend backend =
      useNullHost ? scripting::script_backend::NULL_HOST : scripting::script_backend::DOTNET;
    mServices->scripting = std::make_unique<scripting::script_runtime>(scripting::create_script_host(backend));
    CONJURE_TRY(scripting::register_script_component(*mServices->components));
    mServices->scripting->attach_registry(mServices->components.get());
    mServices->scripting->attach_world(mServices->world.get());
    // Scripts sleep while their entity is inactive (code sweep W3-CS-L4, owner option A): the runtime observes the
    // scene's two activity tags itself, so the scripting module needs no scene code. The scene subsystem registered
    // them; set_activity_tags drops an invalid id silently, so a missing one is reported here.
    const std::array<ecs::component_id, 2> activityTags = {
      mServices->components->id_of<scene::disabled>(),
      mServices->components->id_of<scene::inactive>(),
    };
    if (!activityTags[0].is_valid() || !activityTags[1].is_valid()) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "scripting: scene.disabled or scene.inactive is not registered; scripts keep running on inactive entities"
        );
    }
    mServices->scripting->set_activity_tags(activityTags);
    // A Stop and a Play in one frame restore the configured scale before the new session's OnCreate runs: the
    // runtime reads the application's request, not the scale this frame started at.
    if (context.app != nullptr) {
        const application *app = context.app;
        mServices->scripting->set_time_scale_source([app]() { return app->pending_time_scale(); });
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    if (mServices->physics != nullptr) {
        physics::physics_world *physicsWorld = mServices->physics.get();
        std::vector<scripting::collision_event> *buffer = &mCollisions;
        const scripting::script_runtime *scripts = mServices->scripting.get();
        using collision_span = std::span<const scripting::collision_event>;
        mServices->scripting->set_collision_source([physicsWorld, buffer, scripts]() -> collision_span {
            // A STAY per touching pair per fixed step is converted only while a loaded class overrides
            // OnCollisionStay: without one it costs nothing.
            const bool includeStay = scripts->any_class_has(scripting::script_callback::COLLISION_STAY);
            scripting_subsystem::convert_contacts(physicsWorld->contact_events(), *buffer, includeStay);
            if (scripts->any_class_has(scripting::script_callback::TRIGGER_STAY)) {
                for (const auto &[a, b] : physicsWorld->trigger_stays()) {
                    scripting::collision_event event = {};
                    event.a = a;
                    event.b = b;
                    event.kind = scripting::collision_kind::TRIGGER_STAY;
                    event.stepEnd = physicsWorld->contact_step_end();
                    buffer->push_back(event);
                }
            }
            return *buffer;
        });
    }
#endif

    // OnDestroy must see live entities, so the instances go before the scene tears its entities down (R29). Only
    // the unloading scene's instances go: an additive unload leaves the scripts of every other entity running (code
    // sweep W5-FEATURE-TEST-G, E2). Every instance goes only when scene_manager::unload_leaves_nothing_alive says so
    // (unload_all's final pass, or a scene whose subtrees are the whole world): the entities that belong to no
    // record, such as an unsaved editor scene's authored entities and the roots scripts spawn at run time
    // (Entity.Create, Prefab.Instantiate without a parent), keep running when the last record unloads.
    // scripting_bindings_subsystem ends the script residency on the same query.
    scripting::script_runtime *runtime = mServices->scripting.get();
    const scene::scene_manager *scenes = mServices->scenes.get();
    std::function<void()> progress = {};
    if (context.app != nullptr && context.app->desc().progress) {
        progress = [&context]() { context.app->desc().progress(context, application_progress::LOADING); };
    }
    mScriptAssets.attach(*mServices->assetManager, mServices->assetDatabase.get(), *runtime, std::move(progress));
    mUnloadSubscription = mServices->scenes->on_before_unload().subscribe(
      [this, runtime, scenes](scene::scene_id id, std::span<const ecs::entity> roots) {
          if (runtime->status() != scripting::script_host_status::READY) {
              return;
          }
          std::vector<ecs::entity> unloading = {};
          const bool last = scenes->unload_leaves_nothing_alive(id, roots, unloading);
          if (last) {
              runtime->destroy_all(true);
          } else {
              runtime->destroy_entities(unloading, true);
          }
          // A replacement visits the recorded roots before the unparented objects that scripts spawned.
          // Carry the holds across every collect in that sequence, even before the last callback.
          if (last || scenes->unloading_all()) {
              mScriptAssets.refresh_after_unload(last);
          } else {
              mScriptAssets.update(unloading);
          }
          runtime->flush_saved_data(true);
      }
    );
    mLoadSubscription = mServices->scenes->on_loaded().subscribe([this, runtime](scene::scene_id) {
        mScriptAssets.update();
        runtime->flush_saved_data(true);
    });

    context.scripting = mServices->scripting.get();
    CONJURE_LOG_INFO(LOG_ENGINE, "scripting: runtime constructed ({} host)", useNullHost ? "null" : ".NET");
    return core::result<void>::success();
}

core::result<void> scripting_subsystem::post_startup(engine_context &context) {
    if (mServices->scripting == nullptr) {
        return core::result<void>::success();
    }
    const engine_config &config = *context.config;

    scripting::script_runtime_config runtimeConfig = {};
    runtimeConfig.host.backend = mServices->scripting->backend();
    runtimeConfig.host.managedDirectory = scripting_subsystem_managed_directory(context, *mServices);
    runtimeConfig.initialMode = config.editor ? scripting::script_mode::EDIT : scripting::script_mode::PLAY;

    std::filesystem::path assemblyPath = config.scripting.gameAssembly;
    if (!assemblyPath.empty() && !assemblyPath.is_absolute() && context.project != nullptr) {
        assemblyPath = context.project->root_directory() / assemblyPath;
    }

    // Order invariant (code sweep W5-FEATURE-TEST-H): initialise fills the core entries and runs the runtime's
    // on_core_entries_filled hook (bound by the bindings at step 16 to their counting wrap) before the game assembly
    // below loads, so the load's script_register_class, script_register_field and component_register_managed
    // calls go through the wrap. The assembly must not load before initialise returns.
    const core::result<void> initialised = mServices->scripting->initialise(runtimeConfig);
    if (!initialised.has_value()) {
        const core::error &error = initialised.get_error();
        if (config.scripting.required) {
            // A missing .NET runtime is SCRIPT_RUNTIME_NOT_FOUND (R27); a runtime that exists but failed its
            // handshake or version check is reported as what it is, with the original message.
            const engine_error code = error.is(scripting::scripting_error::RUNTIME_NOT_FOUND)
              ? engine_error::SCRIPT_RUNTIME_NOT_FOUND
              : engine_error::SCRIPT_RUNTIME_INIT_FAILED;
            return core::make_error(code, "script runtime initialisation failed: {}", error.to_string());
        }
        if (config.editor) {
            // The disabled runtime runs nothing and keeps every script component with its data, as the null host does
            // for an editor that found no .NET at all (startup).
            CONJURE_LOG_WARN(LOG_ENGINE, "scripting: runtime unavailable, scripts can't run: {}", error.to_string());
            return core::result<void>::success();
        }
        CONJURE_LOG_WARN(LOG_ENGINE, "scripting: runtime unavailable, scripting disabled: {}", error.to_string());
        disable(context);
        return core::result<void>::success();
    }
    mInitialised = true;

    // The null host that stands in for a missing .NET loads no game assembly: it could only pretend to. In Safe Mode
    // none is loaded at all, and nothing watches for a newer one.
    const bool standsIn = !config.runsProjectCode ||
      (mServices->scripting->backend() == scripting::script_backend::NULL_HOST && !config.scripting.useNullHost);
    if (!assemblyPath.empty() && !standsIn) {
        const core::result<void> loaded = mServices->scripting->load_game_assembly(assemblyPath);
        if (!loaded.has_value()) {
            if (config.scripting.required) {
                return core::make_error(
                  engine_error::SCRIPT_ASSEMBLY_LOAD_FAILED,
                  std::format(
                    "game assembly '{}' did not load: {}",
                    assemblyPath.generic_string(),
                    loaded.get_error().to_string()
                  )
                );
            }
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "scripting: game assembly '{}' did not load: {}",
              assemblyPath.generic_string(),
              loaded.get_error().to_string()
            );
        } else {
#if !CONJURE_DISTRIBUTION
            if (config.scripting.hotReload) {
                mServices->scriptReload =
                  std::make_unique<scripting::hot_reload_controller>(*mServices->scripting, assemblyPath);
            }
#endif
        }
    }
    return core::result<void>::success();
}

core::result<void> scripting_subsystem::register_systems(ecs::scheduler &scheduler, engine_context &context) {
    CONJURE_UNUSED(context);
    if (mServices->scripting == nullptr || !mInitialised) {
        return core::result<void>::success();
    }
    return scripting::register_script_systems(scheduler, *mServices->scripting, mServices->scriptReload.get());
}

// The frame block's ui_capture byte is application::ui_capture() as it is: the bits are the same.
static_assert(static_cast<u8>(ui_capture_flags::POINTER) == scripting::FRAME_UI_CAPTURES_POINTER);
static_assert(static_cast<u8>(ui_capture_flags::KEYBOARD) == scripting::FRAME_UI_CAPTURES_KEYBOARD);
static_assert(static_cast<u8>(ui_capture_flags::GAMEPAD) == scripting::FRAME_UI_CAPTURES_GAMEPAD);

void scripting_subsystem::begin_frame(engine_context &context) {
    if (mServices->scripting == nullptr || context.time == nullptr) {
        return;
    }
    mScriptAssets.update();
    static const platform::input_state EMPTY_INPUT = {};
    const platform::input_state &input = mServices->input != nullptr ? mServices->input->snapshot() : EMPTY_INPUT;
    conjure_frame_block &block = mServices->scripting->frame_block();
    const game_screen screen = context.app != nullptr ? context.app->current_game_screen()
      : game_screen_of(mServices->window.get());
    write_frame_block(block, *context.time, input, screen);
    mServices->scripting->collect_fixed_input();
    // Settled at frame step 3, before this step 5 (19_ui_system.md 4.2); NONE without a router.
    const ui_capture_flags capture = context.app != nullptr ? context.app->ui_capture() : ui_capture_flags::NONE;
    block.ui_capture = static_cast<uint8_t>(capture);
    ++mFrameBlocksWritten;
}

void scripting_subsystem::end_frame(engine_context &) {
    // Managed EndFrame reports only changes to the current asset fields, including edits in place.
    mScriptAssets.update();
}

void scripting_subsystem::shutdown(engine_context &context) {
    context.scripting = nullptr;
    mUnloadSubscription = {};
    mLoadSubscription = {};
    mServices->scriptReload.reset();
    if (mServices->scripting != nullptr) {
        mServices->scripting->set_time_scale_source({});
        mServices->scripting->shutdown();
    }
    mScriptAssets.detach();
    // The modules subsystem shuts down first and has usually destroyed the consumer by now.
    if (mServices->scriptingConsumer != nullptr) {
        mServices->scriptingConsumer->set_runtime(nullptr);
    }
    mServices->scripting.reset();
    mCollisions.clear();
    mInitialised = false;
}

bool scripting_subsystem::headless_holds_scripts_back(const engine_config &config, const project *loaded) noexcept {
    if (config.scripting.enabled || !config.headless || config.editor || loaded == nullptr) {
        return false;
    }
    return names_game_scripts(loaded->description().scripting);
}

void scripting_subsystem::write_frame_block(
  conjure_frame_block &block,
  const engine_time &time,
  const platform::input_state &input,
  const game_screen &screen
) noexcept {
    block.time_seconds = time.time;
    block.unscaled_time_seconds = time.unscaledTime;
    block.delta_time = time.deltaTime;
    block.fixed_delta_time = time.fixedDeltaTime;
    block.time_scale = time.timeScale;
    // Frame step 1 applied every request made before this frame, so the next frame runs at this scale until a new
    // request (time_set_scale, the editor's Play and Stop) moves it.
    block.pending_time_scale = time.timeScale;
    block.unscaled_delta_time = time.unscaledDeltaTime;
    block.frame_index = time.frameIndex;
    block.fixed_step_index = static_cast<uint32_t>(time.fixedStepIndex);

    conjure_input_block &target = block.input;
    static_assert(sizeof(target.keys_down) == sizeof(input.keysDown.words), "key bitset layout is pinned (09 13e)");
    std::memcpy(target.keys_down, input.keysDown.words.data(), sizeof(target.keys_down));
    std::memcpy(target.keys_pressed, input.keysPressed.words.data(), sizeof(target.keys_pressed));
    std::memcpy(target.keys_released, input.keysReleased.words.data(), sizeof(target.keys_released));
    target.mouse_x = input.mousePosition.x - screen.windowOrigin.x;
    target.mouse_y = input.mousePosition.y - screen.windowOrigin.y;
    target.mouse_dx = input.mouseDelta.x;
    target.mouse_dy = input.mouseDelta.y;
    target.scroll_x = input.scrollDelta.x;
    target.scroll_y = input.scrollDelta.y;
    target.mouse_buttons_down = input.mouseButtonsDown;
    target.mouse_buttons_pressed = input.mouseButtonsPressed;
    target.mouse_buttons_released = input.mouseButtonsReleased;
    for (usize pad = 0; pad < platform::MAX_GAMEPADS; ++pad) {
        const platform::gamepad_state &source = input.gamepads[pad];
        conjure_gamepad_state &destination = target.gamepads[pad];
        destination.buttons_down = source.buttonsDown;
        destination.buttons_pressed = source.buttonsPressed;
        destination.buttons_released = source.buttonsReleased;
        for (usize axis = 0; axis < platform::GAMEPAD_AXIS_COUNT; ++axis) {
            destination.axes[axis] = source.axes[axis];
        }
        destination.connected = source.connected ? 1 : 0;
    }

    block.screen_width = screen.pixels.x;
    block.screen_height = screen.pixels.y;
    block.content_scale_x = screen.contentScale.x;
    block.content_scale_y = screen.contentScale.y;
    block.ui_scale = screen.uiScale;
    u8 windowState = 0;
    if (screen.focused) {
        windowState = static_cast<u8>(windowState | scripting::FRAME_WINDOW_FOCUSED);
    }
    if (screen.minimised) {
        windowState = static_cast<u8>(windowState | scripting::FRAME_WINDOW_MINIMISED);
    }
    if (screen.fullscreen) {
        windowState = static_cast<u8>(windowState | scripting::FRAME_WINDOW_FULLSCREEN);
    }
    block.window_state = windowState;
}

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
void scripting_subsystem::convert_contacts(
  std::span<const physics::contact_event> contacts,
  std::vector<scripting::collision_event> &out,
  bool includeStay
) {
    out.clear();
    for (const physics::contact_event &contact : contacts) {
        scripting::collision_event event = {};
        event.impulse = contact.impulse;
        event.stepEnd = contact.stepEnd;
        switch (contact.kind) {
            case physics::contact_kind::ENTER:
                event.kind = scripting::collision_kind::COLLISION_ENTER;
                break;
            case physics::contact_kind::EXIT:
                event.kind = scripting::collision_kind::COLLISION_EXIT;
                break;
            case physics::contact_kind::TRIGGER_ENTER:
                event.kind = scripting::collision_kind::TRIGGER_ENTER;
                break;
            case physics::contact_kind::TRIGGER_EXIT:
                event.kind = scripting::collision_kind::TRIGGER_EXIT;
                break;
            case physics::contact_kind::STAY:
                if (!includeStay) {
                    continue;
                }
                event.kind = scripting::collision_kind::COLLISION_STAY;
                event.impulse = 0.0f;
                break;
        }
        event.a = contact.a;
        event.b = contact.b;
        event.point = contact.point;
        event.normal = contact.normal;
        out.push_back(event);
    }
}
#endif


/*===========================================================================*/
/*===========================================================================*/
// Private methods

void scripting_subsystem::disable(engine_context &context) {
    context.scripting = nullptr;
    mUnloadSubscription = {};
    mLoadSubscription = {};
    if (mServices->scripting != nullptr) {
        mServices->scripting->shutdown();
    }
    mScriptAssets.detach();
    // The module consumer was built over this runtime at step 15; a later managed reload must not reach it.
    if (mServices->scriptingConsumer != nullptr) {
        mServices->scriptingConsumer->set_runtime(nullptr);
    }
    mServices->scripting.reset();
    mInitialised = false;
}

#endif
