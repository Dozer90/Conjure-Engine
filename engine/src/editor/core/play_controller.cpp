#include "conjure/editor/play_controller.h"

#include "editor/core/commands/prefab_files.h"
#include "editor/core/component_access.h"
#include "editor/core/play_placement.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/script_build.h"
#include "editor/core/sprite_choices.h"

#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/platform/window.h"
#include "conjure/scene/transform_system.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_world.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/renderer.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace conjure::editor {

    namespace {
        core::result<void> refresh_play_lists(
          [[maybe_unused]] editor_context &context, [[maybe_unused]] const engine::project_description &project
        ) {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            physics::physics_layer_table layers = {};
            const auto section = project.extensions.root()["physics_layers"];
            if (section.is_valid() && !section.is_null() && context.physics() != nullptr) {
                CONJURE_TRY_ASSIGN(layers, physics::physics_layer_table::from_json(section));
            }
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
            auto *sound = context.engine_context().audio;
            std::vector<audio::group_desc> previous = {};
            if (sound != nullptr) {
                std::vector<audio::group_desc> groups = {};
                for (const auto &row : project.audio.groups) {
                    audio::group_desc group = {};
                    group.name = core::string_id::intern(row.name);
                    if (!row.parent.empty()) {
                        group.parentName = core::string_id::intern(row.parent);
                    }
                    group.gain = row.gain;
                    groups.push_back(group);
                }
                if (groups != sound->settings().groups) {
                    previous = sound->settings().groups;
                    CONJURE_TRY(sound->replace_project_groups(std::move(groups)));
                } else {
                    sound = nullptr;
                }
            }
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (auto *world = context.physics(); world != nullptr) {
                const auto status = world->replace_layers(layers, context.engine().time().fixedDeltaTime);
                if (!status.has_value()) {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
                    if (sound != nullptr) {
                        CONJURE_TRY(sound->replace_project_groups(std::move(previous)));
                    }
#endif
                    return status.get_error();
                }
            }
#endif
            return {};
        }
    }

    struct play_controller::game_sound {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        struct group_state {
            audio::group_id id = {};
            f32 gain = 1.0f;
            bool paused = false;
        };

        std::vector<group_state> groups = {};   // every mix group at start(), the master among them
#endif
        bool pausedByGame = false;              // the mixer's pause before the editor held it
    };

    std::string_view to_string(play_state state) noexcept {
        switch (state) {
            case play_state::EDITING:
                return "editing";
            case play_state::PLAYING:
                return "playing";
            case play_state::PAUSED:
                return "paused";
        }
        return "";
    }

    play_controller::play_controller(editor_context &context) :
        mContext(&context) {}

    play_controller::~play_controller() = default;

    core::result<void> play_controller::start() {
        return start_checked({});
    }

    core::result<void> play_controller::start_checked(const std::function<core::result<void>()> &check) {
        return start_session(check, nullptr);
    }

    core::result<core::json::document> play_controller::start_from_here(
      const std::function<core::result<void>()> &check
    ) {
        core::json::document placed = {};
        CONJURE_TRY(start_session(check, &placed));
        return placed;
    }

    core::result<void> play_controller::start_session(
      const std::function<core::result<void>()> &check, core::json::document *placed
    ) {
        // play.start is refused before it gets here; this holds for whoever starts Play without the command.
        if (mContext->viewed_prefab()) {
            return core::make_error(
              protocol_error_code::BUSY, "A prefab is open for viewing. Choose Back before starting Play."
            );
        }
        if (mContext->safe_mode()) {
            return core::make_error(
              protocol_error_code::SAFE_MODE,
              "The game can't play in Safe Mode: the project's scripts and modules are off."
            );
        }
        if (mState != play_state::EDITING) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              std::format("play.start needs the editing state (currently {})", to_string(mState))
            );
        }
        // project.open refuses while playing; this is the reverse order. The restart at the end of this frame
        // would otherwise carry the session, with its snapshot of the old project's scene, into the new project.
        const editor_host *host = mContext->host();
        if (host != nullptr && host->has_pending_project_open()) {
            return core::make_error(
              protocol_error_code::BUSY,
              "play.start: a project.open is pending; play after the engine has restarted"
            );
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (script_build *scripts = mContext->scripts(); scripts != nullptr) {
            CONJURE_TRY(scripts->allow_play());
        }
#endif
        // A script can load any asset, and one whose import waits would be imported inside that load.
        if (mContext->imports().running()) {
            return core::make_error(
              protocol_error_code::BUSY,
              std::format(
                "play.start: {} asset(s) wait for their import; play once they are done",
                mContext->imports().progress().remaining
              )
            );
        }
        // allow_play() can unload the assembly when the last source was just deleted.
        if (check) {
            CONJURE_TRY(check());
        }
        // The game starts on the prefabs of today: nothing follows while it runs.
        mContext->prefab_following().catch_up(*mContext);
        std::optional<play_placement::placement> startPose = {};
        if (placed != nullptr) {
            mContext->discard_edit_queries();
            CONJURE_TRY_ASSIGN(startPose, play_placement::prepare(*mContext));
            const auto subject = startPose->subject;
            const auto guid = mContext->scene().guid_of(subject.entity);
            if (!guid) {
                return core::make_error(protocol_error_code::ENTITY_NOT_FOUND, "The start object has no scene id.");
            }
            // A game's first callback can rename or remove this object.
            *placed = core::json::object({
              {"guid", guid->to_string()}, {"name", play_placement::name_of(*mContext, subject)},
              {"kind", subject.kind == play_placement::target_kind::CHARACTER ? "character" :
                (subject.kind == play_placement::target_kind::RIGID_BODY ? "rigid_body" : "camera")},
            });
        }
        if (auto *autosave = scene_autosave::get(*mContext)) {
            autosave->tick(*mContext, true);
        }
        mContext->discard_edit_queries();
        core::result<scene::scene_snapshot> snapshot = scene::capture(mContext->scene());
        if (!snapshot.has_value()) {
            return core::make_error(
              protocol_error_code::INTERNAL,
              std::format("the scene snapshot failed: {}", snapshot.get_error().to_string())
            );
        }
        // Before the scripts start, so every OnCreate finds the game UI's instances (19_ui_system.md 17.3), with the
        // settings of the project being edited, which UI commands change while the editor runs. Nothing else has
        // changed yet, so a registry that cannot start leaves the editor editing.
        const engine::project *project = mContext->project();
        const engine::ui_project_settings noProject = {};
        const core::result<void> gameUi =
          mContext->engine().start_game_ui(project != nullptr ? project->description().ui : noProject);
        if (!gameUi.has_value()) {
            const core::error &failure = gameUi.get_error();
            const protocol_error_code code = failure.is(core::error_code::NOT_FOUND)
              ? protocol_error_code::ASSET_NOT_FOUND
              : protocol_error_code::IO_ERROR;
            return core::make_error(
              code,
              std::format("play.start: the game UI did not start: {}", failure.to_string())
            );
        }
        // Restore gains by their old ids before replacing any groups. No script can see half a change.
        restore_mix_groups();
        if (project != nullptr) {
            const auto refresh = refresh_play_lists(*mContext, project->description());
            if (!refresh.has_value()) {
                mContext->engine().stop_game_ui();
                return core::make_error(
                  protocol_error_code::INVALID_ARGS, std::format("play.start: {}", refresh.get_error().to_string())
                );
            }
        }
        mContext->refresh_scene_gravity();
        mSnapshot.emplace(std::move(snapshot).value());
        // A script may load, unload or replace scenes during play: the records go back with the snapshot (F043).
        mSceneRecords = mContext->scene_manager().capture_records();
        const std::span<const core::uuid> selected = mContext->selection().guids();
        mSelectionBackup.assign(selected.begin(), selected.end());
        // Named last, the primary is the primary again when stop() hands the backup to set() (set() drops the
        // duplicate).
        const core::uuid primary = mContext->selection().primary();
        if (!primary.is_null()) {
            mSelectionBackup.push_back(primary);
        }
        mSceneSelected = mContext->selection().scene_selected();
        mContext->undo().set_frozen(true);
        if (startPose) {
            // Last fallible step. No object is touched on failure. Normal transform propagation and the
            // first physics push read the same local transform as the game's OnCreate.
            const auto applied = play_placement::apply(*mContext, *startPose);
            if (!applied.has_value()) {
                mContext->undo().set_frozen(false);
                mSelectionBackup.clear();
                mSceneRecords = {};
                mSnapshot.reset();
                mContext->engine().stop_game_ui();
                return applied.get_error();
            }
        }
        // Before the scripts start, so a time scale their OnCreate sets wins: each session starts at the project's
        // scale whatever the last one left (19_ui_system.md 4.6).
        mContext->engine().restore_configured_time_scale();
        mContext->on_end_listening().emit();
        remember_mix_groups();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // As in a fresh game, the first sync must show the first frame even if Edit already drew it.
        if (auto *playbacks = mContext->engine_context().spritePlaybacks) {
            playbacks->entries.clear();
        }
#endif
        set_script_mode(true);
        mContext->engine().set_simulation_mode(engine::simulation_mode::RUNNING);
        mContext->prefab_following().note_play(true);
        mState = play_state::PLAYING;
        update_audio_starts();
        ++mStateChanges;
        ++mSessionChanges;
        mSessionStartFrame = mContext->frame_index();
        mSimulationFrames = 0;
        mSessionStartFixedStep = mContext->engine().time().fixedStepIndex;
        update_interpolation();
        mSessionStartFixedTime = mContext->engine().time().fixedTime;
        mWarnedUnrecordedEdit = false;
        mWarnedFileEdit = false;
        mFileEdits = {};
        // The list is cleared after every stop already; clearing it here as well means a session that ended without
        // one (a crash, a test that stops the controller by hand) cannot hand stale pins to this one (D16).
        const bool hadPins = mPersist.clear();
        mPersist.remember_levels(*mContext, mSceneRecords);
        mLastPersist = {};
        mTouched.clear();
        mEdits.clear();
        mSnapshotJson.clear();
        // A scene edit during play marks the scene dirty like any other; stop() puts the flag of now back with the
        // scene of now (code sweep F473).
        mDirtyBeforePlay = mContext->scene_dirty();
        ++mMarkerVersion;
        if (hadPins) {
            emit_persist_changed();
        }
        emit_state();
        return core::result<void>::success();
    }

    core::result<void> play_controller::stop(play_stop_mode mode) {
        if (mState == play_state::EDITING) {
            return core::make_error(protocol_error_code::WRONG_PLAY_STATE, "play.stop: the editor is not playing");
        }
        mContext->engine().set_simulation_mode(engine::simulation_mode::PAUSED);
        // A forced step overrides PAUSED: one the engine has not run yet would simulate the restored scene. Without
        // one it still drops the fraction of a step a scaled play.step carried, which belongs to this session only.
        mContext->engine().cancel_fixed_steps();
        if (mPendingStep.has_value()) {
            mPendingStep->reply.fail(protocol_error_code::CANCELLED, "play stopped before the step completed");
            mPendingStep.reset();
        }
        // Kept for play.* until the next start(), not derived from the engine's clocks then: project.open restarts
        // them while editing.
        mEndedFixedSteps = simulation_fixed_steps();
        mEndedSimulationTime = simulation_time();
        // The pins are read now, while the scripts still run in play mode: leaving it runs OnDestroy, which may change
        // the scene, and the restore below replaces it (3.7, 3.13).
        const bool hadPins = !persisted().empty() || !mPersist.mRemovedScripts.empty() || !mPersist.mDisplaced.empty();
        const bool applyPins = mode == play_stop_mode::APPLY_PINS && hadPins && mSnapshot.has_value();
        persist_capture captured = {};
        if (applyPins) {
            mPersist.check_destinations(*mContext, *mSnapshot);
            captured = mPersist.capture(*mContext, *mSnapshot);
        }
        set_script_mode(false);
        // After OnDestroy, which may still dispose its UI subscriptions (19_ui_system.md 17.3).
        mContext->engine().stop_game_ui();
        // After OnDestroy, which may ask for a mode: the pointer is the editor's again, also with no Game panel to
        // see to it, and a mode kept while the editor had the mouse ends with the game.
        mContext->engine().end_game_cursor(mContext->editor_holds_pointer());
        // After OnDestroy, which may set it again: a script's Time.TimeScale ends with the play session.
        mContext->engine().restore_configured_time_scale();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (auto *playbacks = mContext->engine_context().spritePlaybacks) {
            playbacks->entries.clear();
        }
        // After OnDestroy, which may set it again: a script's Rendering.AntiAliasing override ends with the play
        // session, the project's and the scene's group render again from the next frame, and the scene's
        // render_settings components come back with the snapshot restored below.
        renderer::renderer *activeRenderer = mContext->renderer();
        if (activeRenderer != nullptr) {
            activeRenderer->clear_anti_aliasing_override();
        }
#endif
        std::string restoreFailure = "";
        if (mSnapshot.has_value()) {
            const core::result<void> restored = scene::restore(mContext->scene(), *mSnapshot);
            if (!restored.has_value()) {
                restoreFailure = restored.get_error().to_string();
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "play.stop: restoring the scene snapshot failed ({}); the scene is now empty",
                  restoreFailure
                );
                mContext->scene().clear();
            }
            // The records follow the entities: those of start() over the restored scene, none over an emptied one
            // (code sweep F043, 13_scene.md 3.14).
            mContext->scene_manager().restore_records(restoreFailure.empty() ? mSceneRecords : scene::scene_records{});
            mSnapshot.reset();
        }
        mSceneRecords = {};
        // The restored scene is the one of play.start, so it is as clean or dirty as it was then; the pins applied
        // below dirty it again through their commands. An emptied scene no longer matches its file (code sweep F473).
        mContext->set_scene_dirty(restoreFailure.empty() ? mDirtyBeforePlay : true);
        mSnapshotJson.clear();
        const std::vector<core::uuid> selectionBackup = std::exchange(mSelectionBackup, {});
        const auto select_again = [this](const std::vector<core::uuid> &guids) {
            if (mSceneSelected) {
                mContext->selection().select_scene();
                return;
            }
            mContext->selection().set(guids);
            mContext->selection().rebuild(mContext->scene());
        };
        select_again(selectionBackup);
        mContext->undo().set_frozen(false);
        // An Apply made while playing is also a change of the scene of before Play, which it gets below, after the
        // pins: its step takes that scene back to the one the pins left, so History gets it after theirs.
        const bool settles = std::ranges::any_of(mFileEdits.undo, [](const command_inverse &inverse) {
            return filing::waits_for_stop(inverse);
        });
        const auto push_file_edits = [this]() {
            // The restore above took back the scene, not the files: what the session wrote to disk becomes one
            // undoable step now that the stack records again (D21).
            mFileEdits.label = std::string(FILE_EDITS_LABEL);
            (void) mContext->push_undo_step(std::exchange(mFileEdits, {}));
        };
        if (!mFileEdits.undo.empty() && !settles) {
            push_file_edits();
        }
        // After OnDestroy, which may still start a sound, and after the restore, which gives back those of entities.
        end_game_sound();
        mContext->prefab_following().note_play(false);
        mState = play_state::EDITING;
        update_interpolation();
        update_audio_starts();
        ++mStateChanges;
        ++mSessionChanges;
        mLastPersist = {};
        if (applyPins) {
            if (restoreFailure.empty()) {
                mLastPersist = persist_list::apply(*mContext, captured);
                sprite_choices::finish(*mContext, captured, mLastPersist);
            } else {
                // Values read from a scene that is gone have nothing to land on (3.7).
                mLastPersist = persist_list::drop(
                  captured,
                  std::format("the scene snapshot could not be restored ({})", restoreFailure)
                );
            }
            // entity.destroy inside the apply takes guids out of the selection; the selection of before play wins
            // again, less what the apply removed for good.
            std::vector<core::uuid> kept = {};
            for (const core::uuid &guid : selectionBackup) {
                if (!mContext->scene().find_guid(guid).is_null()) {
                    kept.push_back(guid);
                }
            }
            select_again(kept);
        }
        mSpriteClips.clear();
        // What an Apply while playing did to the scene's text is done to the scene of before Play: after the pins,
        // which are its own changes by now, and before the copies follow. Followed first, the copy the Apply came
        // from would keep saying what the prefab's file says now, and never follow it again.
        if (settles) {
            filing::settle_after_play(
              *mContext, mFileEdits.undo, mode == play_stop_mode::APPLY_PINS && restoreFailure.empty()
            );
            push_file_edits();
        }
        // Last, the copies follow the prefabs that changed while the game played: after the scene of play.start is
        // back, and after the pins are its own changes. Followed before, a component pinned as a whole would count
        // as the old prefab's values. A scene that is thrown away next follows nothing. They follow here and not
        // at the next frame: whoever looks at the scene after Stop sees the prefabs an Apply wrote meanwhile.
        if (mode == play_stop_mode::APPLY_PINS && restoreFailure.empty()) {
            mContext->prefab_following().catch_up(*mContext);
        }
        mPersist.clear();
        mTouched.clear();
        mEdits.clear();
        ++mMarkerVersion;
        if (applyPins) {
            mContext->events().emit(editor_event::PERSIST_APPLIED, mLastPersist.to_json());
        }
        if (hadPins) {
            emit_persist_changed();
        }
        emit_state();
        mContext->emit_selection_changed();
        return core::result<void>::success();
    }

    core::result<void> play_controller::pause() {
        if (mState != play_state::PLAYING) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              std::format("play.pause needs the playing state (currently {})", to_string(mState))
            );
        }
        mContext->engine().set_simulation_mode(engine::simulation_mode::PAUSED);
        hold_game_sound(true);
        mState = play_state::PAUSED;
        auto &app = mContext->engine();
        if (!app.game_cursor_released() && !mContext->editor_holds_pointer() &&
            app.game_cursor_mode() == platform::cursor_mode::HIDDEN) {
            const auto released = app.release_game_cursor();
            if (!released.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Could not show the paused cursor: {}", released.get_error().message());
            }
        }
        update_interpolation();
        update_audio_starts();
        ++mStateChanges;
        emit_state();
        return core::result<void>::success();
    }

    core::result<void> play_controller::resume() {
        if (mState != play_state::PAUSED) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              std::format("play.resume needs the paused state (currently {})", to_string(mState))
            );
        }
        if (mPendingStep.has_value()) {
            return core::make_error(protocol_error_code::BUSY, "a play.step is still running");
        }
        mContext->engine().set_simulation_mode(engine::simulation_mode::RUNNING);
        hold_game_sound(false);
        mState = play_state::PLAYING;
        // Only a drawn Game panel knows whether it owns the pointer again.
        update_audio_starts();
        update_interpolation();
        ++mStateChanges;
        emit_state();
        return core::result<void>::success();
    }

    core::result<void> play_controller::step(u32 fixedSteps, async_reply reply) {
        if (mState != play_state::PAUSED) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              std::format("play.step needs the paused state (currently {})", to_string(mState))
            );
        }
        if (fixedSteps == 0) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "fixedSteps must be at least 1");
        }
        if (mPendingStep.has_value()) {
            return core::make_error(protocol_error_code::BUSY, "a play.step is already pending");
        }
        pending_step pending = {};
        pending.reply = reply;
        mPendingStep = pending;
        mContext->engine().step_fixed(fixedSteps);
        // Until tick() sees that the forced frame has run.
        hold_game_sound(false);
        return core::result<void>::success();
    }

    void play_controller::hold_game_sound([[maybe_unused]] bool held) {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        audio::audio_engine *sound = mContext->engine().context().audio;
        if (sound == nullptr || mSoundBeforePlay == nullptr) {
            return;
        }
        if (held) {
            mSoundBeforePlay->pausedByGame = sound->is_paused();
        }
        const bool paused = held || mSoundBeforePlay->pausedByGame;
        if (sound->is_paused() != paused) {
            sound->set_paused(paused);
        }
#endif
    }

    void play_controller::update_audio_starts() {
        // The forced frame of play.step runs the game: its own sounds start in it.
        const bool stepping = mPendingStep.has_value() && !mContext->engine().fixed_steps_pending();
        mContext->engine().context().audioStartsHeld = mState != play_state::PLAYING && !stepping;
    }

    void play_controller::remember_mix_groups() {
        mSoundBeforePlay = std::make_unique<game_sound>();
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        const audio::audio_engine *sound = mContext->engine().context().audio;
        if (sound != nullptr) {
            for (const audio::group_info &group : sound->groups()) {
                mSoundBeforePlay->groups.push_back({.id = group.id, .gain = group.gain, .paused = group.paused});
            }
        }
#endif
    }

    void play_controller::restore_mix_groups() {
        const std::unique_ptr<game_sound> before = std::move(mSoundBeforePlay);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        audio::audio_engine *sound = mContext->engine().context().audio;
        if (sound == nullptr || before == nullptr) {
            return;
        }
        for (const game_sound::group_state &group : before->groups) {
            const std::optional<audio::group_info> now = sound->group(group.id);
            if (!now.has_value()) {
                continue;
            }
            if (now->gain != group.gain) {
                sound->set_group_gain(group.id, group.gain);
            }
            if (now->paused != group.paused) {
                sound->set_group_paused(group.id, group.paused);
            }
        }
#endif
    }

    void play_controller::end_game_sound() {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        audio::audio_engine *sound = mContext->engine().context().audio;
        if (sound != nullptr) {
            sound->stop_all();
            if (sound->is_paused()) {
                sound->set_paused(false);
            }
        }
#endif
    }

    bool play_controller::game_sound_ended() const {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        const audio::audio_engine *sound = mContext->engine().context().audio;
        return sound == nullptr || sound->active_voice_count() == 0;
#else
        return true;
#endif
    }

    void play_controller::update_interpolation() {
        // While editing, paused or stepping, draw the world pose so edits and single steps show immediately.
        // Arm at Play/Resume. Waiting until tick() to turn blending on would miss OnUpdate on the first
        // frame with a fixed step, and turning it on immediately would draw stale poses before that step.
        const engine::application &engine = mContext->engine();
        scene::transform_system &transforms = mContext->scene_manager().transforms();
        if (mState == play_state::PLAYING && engine.context().config->time.interpolatePhysics) {
            transforms.enable_interpolation_after(engine.time().fixedStepIndex);
        } else {
            transforms.set_interpolation_enabled(false);
        }
    }

    void play_controller::tick() {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // Application.Quit may have run inside a callback. Do not tear down its world under it.
        const auto *runtime = mContext->scripting();
        if (!is_editing() && runtime != nullptr && runtime->play_stop_requested()) {
            const auto stopped = stop(play_stop_mode::APPLY_PINS);
            if (!stopped.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Application.Quit: {}", stopped.get_error().message());
            }
            return;
        }
#endif
        if (mState == play_state::PLAYING) {
            ++mSimulationFrames;
        }
        update_audio_starts();
        // Put back at once, a volume the game had at 0 would let the last 5 ms of its sounds be heard.
        if (mState == play_state::EDITING && mSoundBeforePlay != nullptr && game_sound_ended()) {
            restore_mix_groups();
        }
        if (!mPendingStep.has_value()) {
            return;
        }
        // The forced frame takes the request at its start and runs its fixed steps before the layers update, where
        // this runs: once the request is taken the steps have run. Their count is not awaited, since a scaled step
        // may run fewer than asked, none at a time scale of 0 (code sweep F146).
        if (mContext->engine().fixed_steps_pending()) {
            return;
        }
        // The engine returns to PAUSED on its own after a forced step; the state already says so. The sound does not.
        hold_game_sound(true);
        ++mSimulationFrames;
        if (mPendingStep->reply.is_valid()) {
            mPendingStep->reply.succeed(describe());
        }
        mPendingStep.reset();
    }

    void play_controller::apply_engine_mode() {
        if (mState == play_state::EDITING) {
            // Another engine may have taken the place of the one these groups belong to.
            mSoundBeforePlay.reset();
        }
        update_interpolation();
        update_audio_starts();
        switch (mState) {
            case play_state::EDITING:
            case play_state::PAUSED:
                mContext->engine().set_simulation_mode(engine::simulation_mode::PAUSED);
                break;
            case play_state::PLAYING:
                mContext->engine().set_simulation_mode(engine::simulation_mode::RUNNING);
                break;
        }
    }

    void play_controller::note_play_edit(
      const command_inverse &inverse,
      const core::json::value &result,
      u32 clientId
    ) {
        if (mState == play_state::EDITING) {
            return;
        }
        mEdits.note(*mContext, inverse, result, clientId == 0 ? mUiOrigin : edit_origin::CLIENT);
    }

    edit_origin play_controller::changed_by(const persist_entry &entry) {
        return mEdits.changed_by(*mContext, entry);
    }

    void play_controller::note_unrecorded_edit(std::span<const core::uuid> touched) {
        if (mState == play_state::EDITING) {
            return;
        }
        bool marked = false;
        for (const core::uuid &guid : touched) {
            const auto position = std::lower_bound(mTouched.begin(), mTouched.end(), guid);
            if (position == mTouched.end() || *position != guid) {
                mTouched.insert(position, guid);
                marked = true;
            }
        }
        if (marked) {
            ++mMarkerVersion;
        }
        if (mWarnedUnrecordedEdit) {
            return;
        }
        mWarnedUnrecordedEdit = true;
        // Named from the registry, so the warning cannot drift from the flags it describes.
        std::string kept = "";
        for (const command_descriptor *descriptor : mContext->registry().descriptors()) {
            if (!has_flag(descriptor->flags, command_flags::ON_DISK)) {
                continue;
            }
            if (!kept.empty()) {
                kept += ", ";
            }
            kept += descriptor->name;
        }
        mContext->events().emit(
          editor_event::WARNING,
          core::json::object({
            {"code", "UNRECORDED_PLAY_EDIT"},
            {"message", std::format(
               "a scene edit ran during play: it is not recorded for undo and play.stop discards it with the rest "
               "of the play session. Changes to the project's files are kept instead and become the undo entry "
               "'{}' at play.stop: the commands flagged on_disk ({})",
               FILE_EDITS_LABEL,
               kept
             )},
          })
        );
    }

    void play_controller::drop_file_edits() noexcept {
        mFileEdits.expire_files();
        mFileEdits = {};
    }

    void play_controller::keep_file_edit(std::string_view command, command_request replay, command_inverse inverse) {
        if (mState == play_state::EDITING) {
            return;
        }
        if (mFileEdits.undo.empty()) {
            mFileEdits.clientId = replay.clientId;
        }
        // Drag-style merging belongs to the stack's own entries: inside this one every command is its own step.
        replay.coalesceKey = 0;
        mFileEdits.undo.push_back(std::move(inverse));
        mFileEdits.redo.push_back(std::move(replay));
        if (mWarnedFileEdit) {
            return;
        }
        mWarnedFileEdit = true;
        mContext->events().emit(
          editor_event::WARNING,
          core::json::object({
            {"code", "PLAY_FILE_EDIT"},
            {"message", std::format(
               "'{}' changed the project's files during play: play.stop does not take such a change back; it "
               "records every one of this play session as the undo entry '{}'",
               command,
               FILE_EDITS_LABEL
             )},
            {"cmd", command},
          })
        );
    }

    u64 play_controller::simulation_fixed_steps() const noexcept {
        if (mState == play_state::EDITING) {
            return mEndedFixedSteps;
        }
        return mContext->engine().time().fixedStepIndex - mSessionStartFixedStep;
    }

    f64 play_controller::simulation_time() const noexcept {
        if (mState == play_state::EDITING) {
            return mEndedSimulationTime;
        }
        // fixedTime, not time: time keeps running while paused (UPDATE still runs), the simulation does not.
        return mContext->engine().time().fixedTime - mSessionStartFixedTime;
    }

    core::json::document play_controller::describe() const {
        core::json::document document = core::json::document::object();
        document.set("state", to_string(mState));
        document.set("frame", mContext->frame_index());
        document.set("simulationFrame", mSimulationFrames);
        document.set("simulationTime", simulation_time());
        document.set("fixedStepIndex", simulation_fixed_steps());
        return document;
    }

    core::result<persist_pin_result> play_controller::pin(const persist_request &request) {
        CONJURE_TRY_ASSIGN(persist_pin_result result, mPersist.pin(*mContext, snapshot(), request));
        if (result.added) {
            ++mPinsAdded;
            emit_persist_changed();
        }
        return result;
    }

    std::vector<core::error> play_controller::pin_many(std::span<const persist_request> requests) {
        std::vector<core::error> errors = {};
        const u64 before = mPinsAdded;
        for (const auto &request : requests) {
            const auto result = mPersist.pin(*mContext, snapshot(), request);
            if (!result.has_value()) {
                errors.push_back(result.get_error());
            } else if (result.value().added) {
                ++mPinsAdded;
            }
        }
        if (mPinsAdded != before) {
            emit_persist_changed();
        }
        return errors;
    }

    core::result<usize> play_controller::unpin(const persist_unpin_request &request) {
        if (mState == play_state::EDITING) {
            return core::make_error(
              protocol_error_code::WRONG_PLAY_STATE,
              "play.unpersist: pins exist only while playing or paused"
            );
        }
        CONJURE_TRY_ASSIGN(const usize removed, mPersist.unpin(*mContext, request));
        if (removed > 0) {
            emit_persist_changed();
        }
        return removed;
    }

    core::result<core::json::document> play_controller::snapshot_component_json(
      const core::uuid &guid,
      std::string_view component
    ) {
        if (!mSnapshot.has_value()) {
            return core::make_error(protocol_error_code::WRONG_PLAY_STATE, "there is no play session");
        }
        CONJURE_TRY_ASSIGN(
          const ecs::component_id id,
          access::resolve_component_type(mContext->components(), component)
        );
        const std::pair<core::uuid, u16> key(guid, id.value);
        const auto cached = mSnapshotJson.find(key);
        if (cached != mSnapshotJson.end()) {
            return cached->second;
        }
        if (!mSnapshot->contains(guid)) {
            return core::make_error(
              protocol_error_code::ENTITY_NOT_FOUND,
              std::format("entity {} did not exist when play started", guid)
            );
        }
        if (!mSnapshot->has_component(guid, id)) {
            return core::make_error(
              protocol_error_code::COMPONENT_NOT_FOUND,
              std::format(
                "entity {} had no '{}' component when play started",
                guid,
                access::component_name(mContext->components(), id)
              )
            );
        }
        core::result<core::json::document> decoded = mSnapshot->component_json(guid, id, mContext->scene());
        if (!decoded.has_value()) {
            return core::make_error(classify_error(decoded.get_error()), decoded.get_error().message());
        }
        mSnapshotJson.emplace(key, decoded.value());
        return decoded;
    }

    std::optional<bool> play_controller::snapshot_component_enabled(
      const core::uuid &guid, std::string_view component
    ) const {
        const auto id = mContext->components().find(core::string_id(component));
        if (!mSnapshot.has_value() || !id.is_valid() || !mSnapshot->has_component(guid, id)) {
            return std::nullopt;
        }
        const auto &info = mContext->components().info(id);
        if (!info.is_switchable()) {
            return std::nullopt;
        }
        return !mSnapshot->has_component(guid, info.offTag);
    }

    std::optional<bool> play_controller::pin_enabled(const persist_entry &entry, bool before) {
        if (before && entry.play_only_script()) {
            return std::nullopt;
        }
        const auto script = pinned_script(entry);
        if (!script.has_value() && entry.scope != persist_scope::COMPONENT) {
            return std::nullopt;
        }
        if (before && !script.has_value()) {
            return snapshot_component_enabled(entry.entity, entry.component);
        }
        const auto id = mContext->components().find(core::string_id(entry.component));
        const auto &scene = mContext->scene();
        const auto entity = scene.find_guid(entry.entity);
        if (!id.is_valid() || (!before && (entity.is_null() || !scene.world().has_raw(entity, id)))) {
            return std::nullopt;
        }
        if (script.has_value()) {
            const auto value = before ? snapshot_component_json(entry.entity, entry.component) :
              access::read_component(scene, entity, id);
            const u32 index = before && entry.playIndex ? *entry.playIndex : *script;
            if (!value.has_value() || index >= value.value().root()["scripts"].size()) {
                return std::nullopt;
            }
            return value.value().root()["scripts"][index]["enabled"].as_bool(true);
        }
        if (!mContext->components().info(id).is_switchable()) {
            return std::nullopt;
        }
        return scene.world().is_component_enabled(entity, id);
    }

    bool play_controller::touched_in_play(const core::uuid &guid) const noexcept {
        return std::binary_search(mTouched.begin(), mTouched.end(), guid);
    }

    void play_controller::emit_state() {
        mContext->events().emit(editor_event::PLAY_STATE, describe());
    }

    void play_controller::emit_persist_changed() {
        core::json::document entries = core::json::document::array();
        for (const persist_entry &entry : mPersist.entries()) {
            entries.push_back(to_json(entry));
        }
        mContext->events().emit(editor_event::PERSIST_CHANGED, core::json::object({{"entries", entries}}));
    }

    void play_controller::set_script_mode(bool playing) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        scripting::script_runtime *runtime = mContext->scripting();
        if (runtime != nullptr) {
            runtime->set_mode(playing ? scripting::script_mode::PLAY : scripting::script_mode::EDIT);
        }
#else
        (void) playing;
#endif
    }

    edit_origin_scope::edit_origin_scope(play_controller &play, edit_origin origin) noexcept :
        mPlay(&play),
        mPrevious(play.ui_origin()) {
        play.set_ui_origin(origin);
    }

    edit_origin_scope::~edit_origin_scope() {
        mPlay->set_ui_origin(mPrevious);
    }
}
