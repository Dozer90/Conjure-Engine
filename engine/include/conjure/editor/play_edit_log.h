#pragma once

#include "conjure/editor/editor_command.h"
#include "conjure/editor/persist_list.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Who changed what during play (docs/design/04b_editor_widget_kit.md 3.16.3, the Persist table's "Changed by" column;
// 04_editor.md 3.13). While the scene plays or is paused, the dispatcher hands the play controller every scene edit a
// command makes, with the command's origin: the Inspector, a gizmo drag in the Scene view, the editor's other UI, or a
// protocol client. The log keeps, for each place an edit reached (a value inside a component, a whole component, or
// the entity as a whole), the latest edit's origin and what that edit left: the component, every component of an
// entity a command changed as a whole, or that it removed the entity. A value changed without a command was changed
// by the running game (its scripts and systems): it no longer holds what the last edit left, or, with no edit, what
// the snapshot of play.start held; an entity gone without a command removing it last was destroyed by the game. The
// log names only what it can tell from those, never a guess. Main thread only; the play controller clears it at
// play.start and play.stop.

namespace conjure::editor {

    class editor_context;

    /// <summary>
    /// What last changed a value during play.
    /// </summary>
    enum class edit_origin : u8 {
        NONE = 0,       // nothing changed it in this play session
        EDITOR,         // a command of the editor's own UI other than the two below (a menu, the Hierarchy)
        INSPECTOR,      // a command of the Inspector (a value edited there)
        GIZMO,          // a command of a gizmo drag in the Scene view
        CLIENT,         // a command of a protocol client (an agent, a command file, the AI session panel)
        GAME            // no command: the running game, its scripts and systems
    };

    /// <summary>
    /// The wire name of an origin: "none", "editor", "inspector", "gizmo", "client", "game".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(edit_origin origin) noexcept;

    /// <summary>
    /// One place a command changed during play, and the latest such change.
    /// </summary>
    struct play_edit {
        core::uuid entity = {};
        std::string component = "";                     // registered name; "" = the entity as a whole
        std::string pointer = "";                       // inside the component; "" = all of it
        edit_origin origin = edit_origin::EDITOR;
        u64 order = 0;                                  // later edits have larger orders
        // What the edit left, without a running script's runtime state: for a place in a component, the component
        // (none for a component the edit removed); for the entity as a whole, an object of every editable component
        // the entity had right after the edit by registered name (none when the edit removed the entity).
        std::optional<core::json::document> after = std::nullopt;
        std::optional<bool> enabled = std::nullopt;     // own switch alongside a component value
        std::vector<std::string> switchedOff = {};      // switches alongside a whole entity's values
        // The slot order when 'after' was recorded, and the exact attachment if the pointer names one.
        std::vector<u64> scripts = {};
        u64 scriptIdentity = 0;
        bool removed = false;                           // an edit of the entity as a whole that removed the entity
    };

    class CONJURE_API play_edit_log {
        public:
            /// <summary>
            /// The most places the log keeps: past it the oldest place is forgotten, so an agent that sets thousands
            /// of different values in one session costs a bounded amount. A forgotten place's value is then judged
            /// against the snapshot alone (the game, or nothing).
            /// </summary>
            static constexpr usize MAX_PLACES = 4096;

        private:
            std::vector<play_edit> mEdits = {};
            u64 mNextOrder = 1;
            u64 mPlacesVersion = 0;

        public:
            play_edit_log();
            ~play_edit_log();

            play_edit_log(const play_edit_log &) = delete;
            play_edit_log &operator=(const play_edit_log &) = delete;
            play_edit_log(play_edit_log &&) noexcept = default;
            play_edit_log &operator=(play_edit_log &&) noexcept = default;

        public:
            /// <summary>
            /// Records what a command that just ran changed, read from its inverse (which names the places it puts
            /// back) and its result: component.set and set_many their values, component.add and remove a whole
            /// component, entity.rename, set_enabled and set_parent the name, the disabled tag and the parent link,
            /// entity.set_transform each member of the local transform it changed (/position, /rotation, /scale: the
            /// inverse's previous transform against the result's 'local'; the whole transform when no member changed
            /// or the result has no 'local' object, as for a step of a batch), editor.batch each child; any other
            /// command the entities its inverse and result name, as wholes (a created or duplicated entity, a
            /// destroyed or restored subtree, a reverted prefab). Each place keeps its latest edit and what the command
            /// left, read now from the scene: the component, every editable component of an entity changed as a whole,
            /// or that the entity is gone.
            /// </summary>
            void note(
              editor_context &context,
              const command_inverse &inverse,
              const core::json::value &result,
              edit_origin origin
            );

            /// <summary>
            /// Forgets every edit. places_version() keeps counting: it moves once when a place was forgotten.
            /// </summary>
            void clear() noexcept;

            [[nodiscard]] std::span<const play_edit> edits() const noexcept {
                return mEdits;
            }

            /// <summary>
            /// Moves when the log gains a place it did not hold (a later edit of a place it holds does not move it) and
            /// when clear() forgets any place. It never goes back for the log's lifetime, so a UI cache (the
            /// hierarchy's unpinned-change dot) never sees one number in two play sessions.
            /// </summary>
            [[nodiscard]] u64 places_version() const noexcept {
                return mPlacesVersion;
            }

            /// <summary>
            /// What last changed what a pin keeps, during this play session: the origin of the latest command that
            /// changed its place, while the place still holds what that command left (a command that changed the
            /// entity as a whole is held to every component it left); GAME when it holds something else, or when no
            /// command changed it and it differs from the snapshot of play.start; NONE when nothing changed it. A FIELD
            /// pin is judged at its value, a COMPONENT pin by its component, an ENTITY pin by every component its
            /// entity has or had (a children pin by its own entity). A gone entity was destroyed by the command whose
            /// edit removed it when that is the entity's latest edit, and otherwise by the game (no command, or a
            /// command that left it alive, last). NONE while editing.
            /// </summary>
            [[nodiscard]] edit_origin changed_by(editor_context &context, const persist_entry &entry) const;

        private:
            /// <summary>
            /// Keeps the edit as its place's latest; true when the log did not hold the place (places_version moved).
            /// </summary>
            bool keep(play_edit edit);
            [[nodiscard]] const play_edit *latest(
              const core::uuid &entity,
              std::string_view component,
              std::string_view pointer,
              u64 scriptIdentity = 0
            ) const noexcept;
    };

    /// <summary>
    /// Two JSON values compared as values: numbers by their value whatever their spelling (a script field set as 2
    /// while editing reads 2.0 from the running instance), objects regardless of member order.
    /// </summary>
    [[nodiscard]] CONJURE_API bool same_json_value(const core::json::value &left, const core::json::value &right);

    /// <summary>
    /// True when the running form of a component ('live', as component.get reads it) holds what its edited form
    /// held ('before', a play snapshot's scene_snapshot::component_json, or any edited JSON): the script component's
    /// running scripts carry their started and created flags (runtime state, not values) and every field of their
    /// class, where the edited form holds only the fields set while editing, so a field it leaves out compares with the
    /// class default (a class the runtime does not know has no running instance to add fields). Any other component
    /// is compared exactly (core::json::value's ==: an integer never equals a real, so 2 and 2.0 differ, as a native
    /// component writes its numbers one way). 'component' is the registered name.
    /// </summary>
    [[nodiscard]] CONJURE_API bool same_as_edited(
      editor_context &context,
      std::string_view component,
      const core::json::value &live,
      const core::json::value &before
    );

    /// <summary>
    /// True when play changed the value at 'pointer' ("" = the whole component, same_as_edited) of a component: the
    /// running form differs from the edited form there, or only one of them has it. One script entry ("/scripts/1")
    /// compares as same_as_edited compares the scripts, and a script field the edited form leaves out compares with
    /// its class default, as a place inside such a field does with the same place there.
    /// </summary>
    [[nodiscard]] CONJURE_API bool changed_from_edited(
      editor_context &context,
      std::string_view component,
      const core::json::document &live,
      const core::json::document &before,
      std::string_view pointer,
      std::optional<u8> playIndex = {}
    );
}
