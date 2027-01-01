#pragma once

#include "conjure/editor/editor_command.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/api.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_snapshot.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Play mode in the editing world (docs/design/04_editor.md D9, 3.7). EDITING keeps the engine PAUSED and the
// script runtime in EDIT mode; play.start captures a scene snapshot, freezes the undo stack and runs the engine;
// play.stop ends a script's anti-aliasing override, restores the snapshot (guids preserved), remaps the selection
// and thaws the undo stack. A scene edit made while playing is not recorded and goes with the restore; a file edit
// (an ON_DISK command, D21) stays on disk, so the controller keeps its inverse and play.stop pushes all of them as
// one undo entry. play.step forces one frame through application::step_fixed, which runs the fixed steps the time
// scale makes of n (none at a time scale of 0), and answers once that frame ran.
// The game's sound follows (#386): play.pause fades it out and holds it, play.resume lets it go on from there,
// play.step lets it go on for the forced frame, and play.stop ends every sound and gives the mix groups back the volume
// and the pause they had. While the game does not run no audio source starts (engine_context::audioStartsHeld): the
// scene's sources start with the session.
// The clocks play.* report belong to the play session: play.start records the engine's fixedTime and
// fixedStepIndex, the session's time and fixed steps count from there (they stop while paused), and the ended
// session's values stay until the next play.start.
//
// The controller also owns the play-mode persist list (D16, 3.13, persist_list.h): pins made while playing are read
// before the restore and applied after it as one undo entry, by the stop paths that keep the scene. It remembers the
// entities editor commands touched during play and decodes snapshot components on demand, for the "changed in play"
// markers of the UI, and logs who made each scene edit during play (play_edit_log.h): the editor's panels say which
// one they are with an edit_origin_scope around the commands they send, a protocol client is a client.

namespace conjure::editor {

    class editor_context;

    enum class play_state : u8 {
        EDITING = 0,
        PLAYING,
        PAUSED
    };

    /// <summary>
    /// The wire name of a state ("editing").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(play_state state) noexcept;

    /// <summary>
    /// What play_controller::stop() does with the pins of the play session.
    /// </summary>
    enum class play_stop_mode : u8 {
        DISCARD_PINS = 0,       // the scene is thrown away next (shutdown, the restart of project.open)
        APPLY_PINS              // the scene is kept (play.stop, editor.quit {saveChanges}, a module detach)
    };

    class CONJURE_API play_controller {
        public:
            /// <summary>
            /// The label of the undo entry stop() pushes for the file edits of a play session.
            /// </summary>
            static constexpr std::string_view FILE_EDITS_LABEL = "File changes during play";

        private:
            struct pending_step {
                async_reply reply = {};
            };

            struct game_sound;                          // the mix groups at start(), and who paused the mixer

            editor_context *mContext = nullptr;
            std::optional<scene::scene_snapshot> mSnapshot = std::nullopt;
            scene::scene_records mSceneRecords = {};    // the load records at start(), with their asset batches
            std::vector<core::uuid> mSelectionBackup = {};
            bool mSceneSelected = false;                // the scene itself was selected at start(), and no entity
            std::unique_ptr<game_sound> mSoundBeforePlay{};     // from start() until the ended session is silent
            std::optional<pending_step> mPendingStep = std::nullopt;
            undo_entry mFileEdits = {};                 // the ON_DISK commands of this session, pushed by stop()
            mutable persist_list mPersist = {};         // live paths follow script instances during Play
            play_edit_log mEdits = {};                  // who changed what in this session (the "Changed by" column)
            edit_origin mUiOrigin = edit_origin::EDITOR;   // what the UI's commands (client 0) are now
            friend struct sprite_choices;
            std::map<std::pair<core::uuid, std::string>, std::string> mSpriteClips = {};
            persist_report mLastPersist = {};           // what the last stop() did with them
            std::vector<core::uuid> mTouched = {};      // sorted: entities editor commands changed during play
            // Snapshot components decoded for this play session, by guid and component id.
            std::map<std::pair<core::uuid, u16>, core::json::document> mSnapshotJson = {};
            u64 mMarkerVersion = 0;
            play_state mState = play_state::EDITING;
            u64 mSessionStartFrame = 0;
            u64 mSimulationFrames = 0;
            u64 mSessionStartFixedStep = 0;
            f64 mSessionStartFixedTime = 0.0;
            u64 mEndedFixedSteps = 0;
            u64 mStateChanges = 0;
            u64 mSessionChanges = 0;
            u64 mPinsAdded = 0;                         // requests that added an entry, over every session
            f64 mEndedSimulationTime = 0.0;
            bool mWarnedUnrecordedEdit = false;
            bool mWarnedFileEdit = false;
            bool mDirtyBeforePlay = false;              // the scene's dirty flag at start(), which stop() puts back

        public:
            explicit play_controller(editor_context &context);
            ~play_controller();

            play_controller(const play_controller &) = delete;
            play_controller &operator=(const play_controller &) = delete;

        public:
            /// <summary>
            /// EDITING -> PLAYING: snapshot, with the scene manager's load records (capture_records, whose batch
            /// copies keep the loaded scenes' assets resident until stop()), the scene's dirty flag kept for stop(),
            /// freeze undo, PLAY scripts, RUNNING engine, the session's clocks back to 0. WRONG_PLAY_STATE otherwise;
            /// a failed snapshot is INTERNAL and nothing changes. BUSY while a project.open is pending and while
            /// imports the start put off are left (background_imports): a script may load any asset.
            /// </summary>
            [[nodiscard]] core::result<void> start();

            /// <summary>
            /// Like start(), with a final read-only check after refreshing the script assembly. An error refuses
            /// Play before the snapshot or any game callback. The check runs inline and must not change the session.
            /// </summary>
            [[nodiscard]] core::result<void> start_checked(const std::function<core::result<void>()> &check);

            /// <summary>
            /// Like start_checked(), placing a character, a Rigid Body, or the game camera once, between the scene
            /// snapshot and the first script callback. Returns the object's guid, name and kind. No automatic
            /// persist pin.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> start_from_here(
              const std::function<core::result<void>()> &check
            );

            /// <summary>
            /// PLAYING or PAUSED -> EDITING: PAUSED engine, a forced step not run yet cancelled (its play.step
            /// answers CANCELLED) and the fraction of a step a scaled play.step carried dropped
            /// (application::cancel_fixed_steps); with APPLY_PINS the pinned values read (before the script
            /// runtime leaves play mode, since OnDestroy may change the scene); EDIT scripts; then, when the engine has
            /// a renderer, its anti-aliasing override (renderer::set_anti_aliasing, C# Rendering.AntiAliasing)
            /// cleared, so one set in the session or by OnDestroy does not outlive it and the project's and the
            /// scene's group render again; snapshot restored, then the load records of start() (restore_records:
            /// scenes loaded during play are forgotten, unloaded or replaced ones come back under their ids, and loads
            /// and unloads still pending are dropped); a failed restore logs an ERROR, leaves the scene empty with no
            /// record and drops the read values; the scene's dirty flag put back to what it was at start(), since the
            /// scene is again the one it was then (set after a failed restore: the scene differs from its file);
            /// selection remapped; undo thawed; the file edits kept by keep_file_edit() pushed as one undo entry
            /// labelled FILE_EDITS_LABEL (also after a failed restore: the files do not depend on the scene); the read
            /// values applied as one more entry (persist_list::apply) and the selection of before play put back once
            /// more, since the apply may destroy entities (the applied values mark the scene dirty like any scene
            /// edit); the pins cleared. When a prefab was applied while playing, the entry of the file edits comes
            /// after the read values instead: the restored scene first gets what that Apply did to the scene's text,
            /// which marks it dirty, and the entry takes that back with the file. Before the read values are applied,
            /// every sound of the game ends; once they have faded out, tick() gives the mix groups the gains and
            /// pauses of start() back.
            /// Emits persist.applied (APPLY_PINS with pins), persist.changed (when there were pins), play.state with
            /// the ended session's clocks, which stay until the next start(), and selection.changed. The default
            /// discards the pins: only the paths that keep the scene apply them.
            /// </summary>
            [[nodiscard]] core::result<void> stop(play_stop_mode mode = play_stop_mode::DISCARD_PINS);

            /// <summary>
            /// PLAYING -> PAUSED.
            /// </summary>
            [[nodiscard]] core::result<void> pause();

            /// <summary>
            /// PAUSED -> PLAYING.
            /// </summary>
            [[nodiscard]] core::result<void> resume();

            /// <summary>
            /// PAUSED only: the next frame is forced (application::step_fixed): it takes fixedSteps fixed steps of
            /// unscaled time and runs the fixed steps the time scale makes of them, carrying a fraction of a step to
            /// the next play.step of the session, so at a time scale of 0 it advances nothing (code sweep F146). The
            /// reply completes in tick() once that frame has run (application::fixed_steps_pending turned
            /// false), however many steps it ran. A second step while one is pending is BUSY; zero steps are
            /// INVALID_ARGS.
            /// </summary>
            [[nodiscard]] core::result<void> step(u32 fixedSteps, async_reply reply);

            /// <summary>
            /// Once per frame, after the frame's fixed steps (the editor's layer update): completes a pending step
            /// whose forced frame has run and counts simulation frames.
            /// </summary>
            void tick();

            /// <summary>
            /// Puts the engine into the mode the state requires (PAUSED while EDITING): called after the
            /// engine is (re)initialised.
            /// </summary>
            void apply_engine_mode();

            /// <summary>
            /// A scene edit ran while not EDITING: it is not recorded for undo and stop() discards it with the
            /// snapshot restore. Emits warning UNRECORDED_PLAY_EDIT once per session; its message names the
            /// ON_DISK commands, whose file changes are kept instead. 'touched' are the guids the edit named, kept for
            /// touched_in_play() until the session ends.
            /// </summary>
            void note_unrecorded_edit(std::span<const core::uuid> touched = {});

            /// <summary>
            /// Logs what a scene edit that ran while not EDITING changed (play_edit_log::note), as the edit of the UI
            /// origin of now (edit_origin_scope) for the UI's client 0, of a protocol client otherwise. Ignored while
            /// EDITING.
            /// </summary>
            void note_play_edit(const command_inverse &inverse, const core::json::value &result, u32 clientId);

            /// <summary>
            /// Who changed what this session's scene edits reached (empty while EDITING; start() and stop() clear it).
            /// </summary>
            [[nodiscard]] const play_edit_log &edits() const noexcept {
                return mEdits;
            }

            /// <summary>
            /// What last changed what a pin keeps during this play session (play_edit_log::changed_by): the Persist
            /// panel's "Changed by" and play.persisted's changedBy. NONE while EDITING.
            /// </summary>
            [[nodiscard]] edit_origin changed_by(const persist_entry &entry);

            /// <summary>
            /// The origin the UI's commands (client 0) are logged with: EDITOR unless a panel's edit_origin_scope says
            /// otherwise.
            /// </summary>
            [[nodiscard]] edit_origin ui_origin() const noexcept {
                return mUiOrigin;
            }

            /// <summary>
            /// Sets the UI's origin; edit_origin_scope sets it for a scope and puts the one before back.
            /// </summary>
            void set_ui_origin(edit_origin origin) noexcept {
                mUiOrigin = origin;
            }

            /// <summary>
            /// Keeps the replay and the inverse of an ON_DISK command that ran while not EDITING (code sweep
            /// F089): its effect lives in the project's files, which the snapshot restore does not touch, so
            /// stop() pushes everything kept, in the order it ran, as one undo entry. Emits warning PLAY_FILE_EDIT
            /// once per session with the command's name as cmd. Ignored while EDITING, when the undo stack
            /// records the command itself.
            /// </summary>
            void keep_file_edit(std::string_view command, command_request replay, command_inverse inverse);

            /// <summary>
            /// Forgets the file edits kept so far: a change that was not recorded came after them.
            /// </summary>
            void drop_file_edits() noexcept;

            /// <summary>
            /// The scene stop() brings back differs from its file: a reload dropped values it has there.
            /// </summary>
            void dirty_after_stop() noexcept {
                mDirtyBeforePlay = true;
            }

            /// <summary>
            /// The file edits kept in this play session so far (what the entry stop() pushes will hold); 0 while
            /// EDITING.
            /// </summary>
            [[nodiscard]] usize kept_file_edits() const noexcept {
                return mFileEdits.undo.size();
            }

            [[nodiscard]] play_state state() const noexcept {
                return mState;
            }

            [[nodiscard]] bool is_editing() const noexcept {
                return mState == play_state::EDITING;
            }

            /// <summary>
            /// True when a preview can use the editor's mixer. After Stop the last game voices
            /// must fade out and the saved gains return before a looping preview can start.
            /// </summary>
            [[nodiscard]] bool can_listen() const noexcept {
                return is_editing() && !mSoundBeforePlay;
            }

            /// <summary>
            /// How many state transitions start(), stop(), pause() and resume() made so far (failed calls do not
            /// count). An asynchronous command compares it at completion with the value at dispatch: equal values
            /// mean the play state never changed in between, even across a stop and a start that ended in the
            /// state it began in (code sweep F736).
            /// </summary>
            [[nodiscard]] u64 state_changes() const noexcept {
                return mStateChanges;
            }

            /// <summary>Counts starts and stops, even between draws. Pause and Resume keep the session.</summary>
            [[nodiscard]] u64 session_changes() const noexcept {
                return mSessionChanges;
            }

            /// <summary>
            /// Frames simulated in this play session (play.step counts one); while EDITING the count of the
            /// session that ended last (0 before the first play.start).
            /// </summary>
            [[nodiscard]] u64 simulation_frame() const noexcept {
                return mSimulationFrames;
            }

            /// <summary>
            /// Fixed steps run in this play session, from the engine's fixedStepIndex at play.start; while EDITING
            /// the count of the session that ended last (0 before the first play.start).
            /// </summary>
            [[nodiscard]] u64 simulation_fixed_steps() const noexcept;

            /// <summary>
            /// Simulated seconds of this play session, from the engine's fixedTime at play.start: it advances only
            /// with fixed steps, so it stops while paused; while EDITING the time of the session that ended last.
            /// </summary>
            [[nodiscard]] f64 simulation_time() const noexcept;

            [[nodiscard]] bool has_pending_step() const noexcept {
                return mPendingStep.has_value();
            }

            /// <summary>
            /// Pins a field, a component or an entity (persist_list::pin) and emits persist.changed when the list
            /// changed. WRONG_PLAY_STATE while EDITING.
            /// </summary>
            [[nodiscard]] core::result<persist_pin_result> pin(const persist_request &request);

            /// <summary>
            /// Pins several values in order for one Inspector edit. Keeps each success, returns the individual
            /// errors, and emits persist.changed once with the final list if any request added a pin.
            /// </summary>
            [[nodiscard]] std::vector<core::error> pin_many(std::span<const persist_request> requests);

            /// <summary>
            /// How many requests added an entry (persist_pin_result::added) since the controller was made, over
            /// every play session: the Inspector's pins, Alt+click, entity pins and the protocol's play.persist alike.
            /// A request an existing pin covered, an unpin and play.start's clearing of the list do not move it. The
            /// workspace brings the Persist panel forward when it grows.
            /// </summary>
            [[nodiscard]] u64 pins_added() const noexcept {
                return mPinsAdded;
            }

            /// <summary>
            /// Removes pins (persist_list::unpin) and emits persist.changed when any went.
            /// </summary>
            [[nodiscard]] core::result<usize> unpin(const persist_unpin_request &request);

            /// <summary>
            /// The pins of this play session (empty while EDITING).
            /// </summary>
            [[nodiscard]] const persist_list &persisted() const noexcept {
                if (mContext != nullptr && !mPersist.empty()) {
                    mPersist.follow_pins(*mContext);
                }
                return mPersist;
            }

            /// <summary>
            /// What the last stop() did with the pins (empty before the first stop with pins).
            /// </summary>
            [[nodiscard]] const persist_report &last_persist_report() const noexcept {
                return mLastPersist;
            }

            /// <summary>
            /// The snapshot of the running play session; nullptr while EDITING.
            /// </summary>
            [[nodiscard]] const scene::scene_snapshot *snapshot() const noexcept {
                return mSnapshot.has_value() ? &*mSnapshot : nullptr;
            }

            /// <summary>
            /// The component as the entity held it when play started, in the form component.get reads the live one
            /// (scene_snapshot::component_json): an unchanged component compares equal, except a running script (its
            /// live JSON adds "started" and "created" and the class's default fields) and a reflected reference to an
            /// entity destroyed during play (a guid here, null live). Decoded on demand and cached for the play
            /// session. WRONG_PLAY_STATE while EDITING, ENTITY_NOT_FOUND for a guid the snapshot does not hold (an
            /// entity created during play), COMPONENT_NOT_FOUND when the entity had no such component, the
            /// errors of the type name otherwise.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> snapshot_component_json(
              const core::uuid &guid,
              std::string_view component
            );

            /// <summary>
            /// True when an editor command changed the entity during this play session (the hierarchy marker; it
            /// never diffs the scene). False while EDITING.
            /// </summary>
            [[nodiscard]] bool touched_in_play(const core::uuid &guid) const noexcept;

            /// <summary>
            /// The switch of a component when Play started. Empty for missing or unswitchable components.
            /// </summary>
            [[nodiscard]] std::optional<bool> snapshot_component_enabled(
              const core::uuid &guid, std::string_view component
            ) const;

            /// <summary>
            /// The current or original switch of a pinned component or script section, if it has one.
            /// </summary>
            [[nodiscard]] std::optional<bool> pin_enabled(const persist_entry &entry, bool before);

            /// <summary>
            /// The entities editor commands changed during this play session, sorted.
            /// </summary>
            [[nodiscard]] std::span<const core::uuid> touched_entities() const noexcept {
                return mTouched;
            }

            /// <summary>
            /// Moves whenever a play-mode marker can change: a pin, an unpin, an entity touched for the first time,
            /// play.start and play.stop. UI caches compare it instead of the lists.
            /// </summary>
            [[nodiscard]] u64 marker_version() const noexcept {
                return mMarkerVersion + persisted().version();
            }

            /// <summary>
            /// The play.state event and the play.* results: {state, frame (the engine frame), simulationFrame,
            /// simulationTime, fixedStepIndex}, the last three from this play session (simulation_frame(),
            /// simulation_time(), simulation_fixed_steps()).
            /// </summary>
            [[nodiscard]] core::json::document describe() const;

        private:
            [[nodiscard]] core::result<void> start_session(
              const std::function<core::result<void>()> &check, core::json::document *placed
            );

            void emit_state();
            void emit_persist_changed();
            void set_script_mode(bool playing);
            void update_interpolation();

            /// <summary>
            /// Holds the game's sound at silence, or lets it go on from where it was held, unless the game had paused
            /// the mixer itself; each with the audio engine's short fade.
            /// </summary>
            void hold_game_sound(bool held);

            /// <summary>
            /// Sets engine_context::audioStartsHeld: true unless the game runs, in play or in a forced frame.
            /// </summary>
            void update_audio_starts();

            void remember_mix_groups();

            /// <summary>
            /// Puts back the gain and the pause of each mix group that a script or a module changed since
            /// remember_mix_groups(). Nothing the second time.
            /// </summary>
            void restore_mix_groups();

            /// <summary>
            /// Ends every sound of the game, those its scripts started without an entity too, and a pause of the
            /// mixer. The mix groups follow in tick(), once the voices have faded out.
            /// </summary>
            void end_game_sound();

            /// <summary>
            /// True when no voice is left, fading ones included.
            /// </summary>
            [[nodiscard]] bool game_sound_ended() const;
    };

    /// <summary>
    /// The origin of the commands the UI sends while the scope lives (the Inspector's edits, a gizmo drag's), so the
    /// play edit log tells them apart; the origin before it is put back when it ends. Main thread, around the drawing
    /// that sends the commands. Cannot be copied or moved: it restores the controller it was given.
    /// </summary>
    class CONJURE_API edit_origin_scope {
        private:
            play_controller *mPlay = nullptr;
            edit_origin mPrevious = edit_origin::EDITOR;

        public:
            edit_origin_scope(play_controller &play, edit_origin origin) noexcept;
            ~edit_origin_scope();

            edit_origin_scope(const edit_origin_scope &) = delete;
            edit_origin_scope &operator=(const edit_origin_scope &) = delete;
            edit_origin_scope(edit_origin_scope &&) = delete;
            edit_origin_scope &operator=(edit_origin_scope &&) = delete;
    };
}
