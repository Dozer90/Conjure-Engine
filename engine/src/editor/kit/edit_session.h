#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The one edit session the kit's text fields share (docs/design/04b_editor_widget_kit.md 3.16.1, graft 4; phase 0
// memo, section 1). A field paints itself until it is activated; then ImGui's TempInputText edits one reused buffer
// over the field's rectangle with ImGui's frame made invisible, and the session reports started, changed, committed or
// cancelled. Only one item is active at a time, but a field drawn earlier in a frame can take the activation from one
// drawn later: the displaced field's final text, with the text its edit started from, moves to a one-slot pending
// commit that the field collects the next time it is drawn.
//
// The id coupling: InputTextEx rehashes its label, so a field's id must be that of its hidden label "##<key>"
// (field_id) and the same label is passed to edit(). kit_context owns one session. Main thread, inside an ImGui frame.
//
// A number field's drag is a session too: only one item is active at a time, so one slot holds the field being dragged
// and the value its drag started from (put back on Escape, compared at the end for committed or cancelled), exactly:
// a float field's as a 64-bit float, an integer field's as a 64-bit integer.
//
// The code ligatures in the active edit field (3.16.2, phase 4): given the typography and a mono role whose font
// replays them, the session draws the edit's text itself, shaped, at ImGui's text origin and scroll, while ImGui's own
// text and caret are drawn transparent; a run of substituted cells that holds the caret (touches it on either side)
// is drawn as plain characters, so typing "!", "=", "=" shows each step before it joins. The selection stays ImGui's,
// and the caret is drawn where and when ImGui would draw it (its blink), in the edit's text colour.
//
// Characters no text has used yet (typography::prepare). ImGui measures an edited text itself, for its caret, selection
// and scroll, so their glyphs are added before it does: the buffer's before the edit runs, and what is typed or pasted
// in ImGui's edit callback, which runs before it draws. A text with accents stored apart from their letters is drawn
// by the session in every role, as the code ligatures are: ImGui would draw such an accent on the next letter. The
// caret still stops between a letter and its accent, and Backspace takes the accent first.
//
// The session belongs to the ImGui context it began in: the ids it holds mean nothing in another one. It follows that
// context through its shutdown hook, as theme_applier does: a context destroyed while an edit is open forgets the edit
// (reset()), so a context made later, even at the same address, never receives it. The first begin(), begin_drag(),
// collect(), has_ended(), edit() or run() in another live context forgets it too and follows that one, so an edit begun
// in one context is never committed into a field of another.

struct ImFont;
struct ImGuiContext;
struct ImGuiContextHook;
struct ImGuiInputTextCallbackData;

namespace conjure::editor::kit {

    class typography;

    /// <summary>
    /// The capacity of the shared edit buffer for a field's edit in bytes, its terminating zero included: a longer text
    /// is cut at a character boundary and edited read-only, so a cut text is never committed. An unbounded edit (a
    /// field that takes a text of any length, text_field_props::unbounded) grows the buffer instead, as far as its text
    /// goes; multi-line texts need their own InputTextEx call.
    /// </summary>
    inline constexpr usize EDIT_BUFFER_SIZE = 1024;

    /// <summary>
    /// What holds a number field by its track (number_field_props::track): nothing, the pointer on the track, or a
    /// Left or Right arrow pressed while the keyboard was on the field.
    /// </summary>
    enum class track_hold : u8 {
        NONE = 0,
        POINTER,
        ARROWS
    };

    /// <summary>
    /// A text committed in a number field, and where: the component of a vector or the channel of a colour ('part'),
    /// and whether the field is a colour picker's, whose channels are red, green, blue and alpha whatever form its row
    /// shows.
    /// </summary>
    struct typed_text {
        std::string_view text = {};
        u8 part = 0;
        bool picker = false;
    };

    /// <summary>
    /// A row that edits several objects at once. The field works a text out over the one value it was given; the row
    /// does the same for each object's own value.
    /// </summary>
    class typed_text_reader {
        public:
            virtual ~typed_text_reader() = default;

            /// <summary>
            /// Called before the field writes the number it read. False when one of the objects cannot take the text:
            /// the field then keeps its value and reports the edit cancelled and refused.
            /// </summary>
            [[nodiscard]] virtual bool read(const typed_text &typed) = 0;
    };

    class edit_session {
        private:
            // At least EDIT_BUFFER_SIZE; an unbounded edit grows it, and the memory is kept for the next edits.
            std::vector<char> mBuffer = std::vector<char>(EDIT_BUFFER_SIZE, '\0');
            std::string mInitialText = {};
            std::string mPendingText = {};
            std::string mPendingInitialText = {};
            ImGuiContext *mContext = nullptr;   // the context the session follows (nullptr: none yet, or destroyed)
            u32 mContextHook = 0;               // the shutdown hook on mContext
            rect mFrame = {};                   // where the owner's edit last ran
            u32 mOwner = 0;
            u32 mPendingOwner = 0;
            u32 mHeldNumber = 0;                // mouse hold, even before the first change
            i32 mHeldNumberFrame = -1;
            u32 mTrackItem = 0;                 // the number field last held by its track
            std::optional<f32> mTrackGrab = {};  // the press on the knob, this far right of its middle
            track_hold mTrackHold = track_hold::NONE;
            u32 mDragOwner = 0;
            u32 mDragItem = 0;                 // active item of a surface that reported a drag
            u64 mDrags = 0;                     // how many drags reported a change since the session was made
            i32 mDragFrame = -1;                // the ImGui frame in which the last of them reported one
            i32 mEscapedUnchangedFrame = -1;    // the ImGui frame in which Escape ended an edit with nothing to revert
            f64 mDragStart = 0.0;
            i64 mIntegerDragStart = 0;
            u32 mPasteRow = 0;                  // the row the last Shift + left press on a row's values was on
            f64 mPastePressed = 0.0;            // when ImGui saw that press (ImGuiIO::MouseClickedTime)
            bool mCut = false;                  // the owner's text did not fit the buffer: its edit is read-only
            bool mPendingCut = false;
            bool mInScene = false;              // current drawing scope, independent of both stored edits
            bool mOwnerInScene = false;
            bool mPendingInScene = false;
            bool mUnbounded = false;            // the owner's edit grows the buffer as its text does
            typed_text_reader *mReader = nullptr;   // the row being drawn, where it edits several objects
            u8 mTypedPart = 0;                  // the component being drawn, of a vector or a colour
            bool mTypedInPicker = false;        // a colour picker's fields are being drawn

        public:
            edit_session();

            /// <summary>
            /// Removes the shutdown hook from the context the session follows, while that context exists.
            /// </summary>
            ~edit_session();

            edit_session(const edit_session &) = delete;
            edit_session &operator=(const edit_session &) = delete;
            edit_session(edit_session &&) = delete;
            edit_session &operator=(edit_session &&) = delete;

        public:
            /// <summary>
            /// Starts editing 'text' for the field 'id'. A field still holding the session is displaced: its buffer
            /// and the text its edit started from move to the pending slot (collect) before the buffer is reused. A
            /// text longer than EDIT_BUFFER_SIZE holds is cut at a character boundary (never inside a UTF-8 sequence)
            /// and edited read-only, with a warning: it can be selected and copied, and it is never committed. With
            /// 'unbounded' the buffer takes the whole text and grows as it is typed or pasted (ImGui's resize
            /// callback), so nothing is cut.
            /// </summary>
            void begin(u32 id, std::string_view text, bool unbounded = false);

            /// <summary>
            /// Collects the end of a field's edit that happened while it was not drawn: true when 'id' was displaced
            /// (its final text is in the pending slot) or its edit ended without it (ImGui let go of the item). Then
            /// 'result' says committed (the final text differs from the text the edit started from, and was not cut)
            /// and 'text' holds the final text, or cancelled and 'text' is left as it is.
            /// </summary>
            bool collect(u32 id, std::string &text, edit_result &result);

            /// <summary>
            /// True when collect() would report the end of the edit of 'id' (it was displaced, or ImGui let go of it),
            /// so a field formats its value for collect() only then.
            /// </summary>
            [[nodiscard]] bool has_ended(u32 id);

            /// <summary>
            /// Runs one frame of the edit over 'frame', the field's rectangle: ImGui's hover test, its click and its
            /// caret placement use the whole rectangle, so wherever a click starts an edit ImGui takes it.
            /// TempInputText edits the shared buffer with ImGui's frame invisible, its text inset by 'padding' (the
            /// left and top insets; the kit has painted the field), in 'font' (nullptr: the current font) and
            /// 'textColour' (a packed ImGui colour; 0: ImGui's text colour). What it draws is clipped to 'clip' (the
            /// frame when nullopt), so a scrolled text never covers the field's icon or edge. 'hiddenLabel' is
            /// "##<key>", whose id is 'id'. A frame without area ends the edit as a click elsewhere does (ImGui would
            /// size its item from the window). When the edit ends this frame, 'text' receives the final text on a
            /// commit and the session is released. Returns started false (begin() reports nothing), changed when the
            /// buffer changed this frame, committed or cancelled when the edit ended, and submitted when Enter (or the
            /// keypad's) ended it. With 'shaper', the typography 'font' belongs to as the font of 'role', the session
            /// adds the glyphs the text needs, and draws the text itself when the role shapes (typography::shapes) or
            /// the text holds accents stored apart from their letters (see the header comment).
            /// </summary>
            edit_result edit(
              const rect &frame,
              u32 id,
              const char *hiddenLabel,
              i32 inputFlags,
              ImFont *font,
              const math::vec2 &padding,
              std::string &text,
              u32 textColour = 0,
              const std::optional<rect> &clip = std::nullopt,
              const typography *shaper = nullptr,
              type_role role = type_role::BODY
            );

            /// <summary>
            /// edit() without a string to receive the final text: when the edit ends this frame, buffer() holds that
            /// text until the next begin(). A caller that parses the text (a number field) needs no string of its
            /// own, so the frames of an edit allocate nothing.
            /// </summary>
            edit_result run(
              const rect &frame,
              u32 id,
              const char *hiddenLabel,
              i32 inputFlags,
              ImFont *font,
              const math::vec2 &padding,
              u32 textColour = 0,
              const std::optional<rect> &clip = std::nullopt,
              const typography *shaper = nullptr,
              type_role role = type_role::BODY
            );

            /// <summary>
            /// True while 'id' holds the session.
            /// </summary>
            [[nodiscard]] bool owns(u32 id) const noexcept {
                return id != 0 && mOwner == id;
            }

            /// <summary>
            /// The id of the field being edited; 0 when none is.
            /// </summary>
            [[nodiscard]] u32 owner() const noexcept {
                return mOwner;
            }

            /// <summary>
            /// The rectangle of the field being typed in, as its edit last ran (before the field is drawn, the last
            /// frame's); nullopt when none is.
            /// </summary>
            [[nodiscard]] std::optional<rect> typing_area() const;

            /// <summary>
            /// The id of the displaced field whose final text waits in the pending slot for collect(); 0 when none.
            /// </summary>
            [[nodiscard]] u32 pending_owner() const noexcept {
                return mPendingOwner;
            }

            /// <summary>
            /// The text being edited.
            /// </summary>
            [[nodiscard]] std::string_view buffer() const noexcept;

            /// <summary>
            /// True in the frame Escape ended an edit whose text was the one it started from (nothing to put back): a
            /// dialog takes that Escape as its own, where an Escape that put a changed text back is the edit's alone.
            /// </summary>
            [[nodiscard]] bool escaped_unchanged_this_frame() const noexcept;

            /// <summary>
            /// Notes the active mouse-held number each frame it is submitted. Text and keyboard edits do not hold it.
            /// </summary>
            void hold_number(u32 id) noexcept;

            /// <summary>
            /// Notes how the number field that just became active is held: by its track, taken on the knob 'grab'
            /// pixels right of its middle (nullopt: beside it), or not (NONE: a scrub of its value, or a tweak that
            /// Space started).
            /// </summary>
            void hold_track(u32 id, track_hold hold, std::optional<f32> grab = std::nullopt) noexcept;

            /// <summary>
            /// How the number field 'id' is held by its track; NONE as soon as it is no longer ImGui's active item.
            /// </summary>
            [[nodiscard]] track_hold track_held(u32 id) const noexcept;

            /// <summary>
            /// How far right of its middle the pointer took the knob; nullopt when it pressed the track beside it.
            /// </summary>
            [[nodiscard]] std::optional<f32> track_grab() const noexcept {
                return mTrackGrab;
            }

            /// <summary>
            /// The click in logical window coordinates while this frame's number still owns the mouse. Ask for an
            /// existing hold only while locked, so losing the lock cannot start it again without a fresh press.
            /// nullopt for a number held by its track: the knob follows the pointer, which stays in sight.
            /// </summary>
            [[nodiscard]] std::optional<math::vec2> number_press(bool includeHeld) const noexcept;

            /// <summary>
            /// Whether the pointer still holds a value, including a number before the first change.
            /// </summary>
            [[nodiscard]] bool holds_value() const noexcept;

            /// <summary>
            /// Asks 'reader' about each text committed in a number field from here on; nullptr for nobody. Set while a
            /// row's fields are drawn, so it is never kept past them.
            /// </summary>
            void read_typed(typed_text_reader *reader) noexcept {
                mReader = reader;
            }

            /// <summary>
            /// Notes which component the next number field is (typed_text::part).
            /// </summary>
            void type_part(u8 part) noexcept {
                mTypedPart = part;
            }

            /// <summary>
            /// Notes that the next number fields are a colour picker's (typed_text::picker).
            /// </summary>
            void type_in_picker(bool picker) noexcept {
                mTypedInPicker = picker;
            }

            /// <summary>
            /// True when the text of the number field being drawn may be written: nobody reads it, or its reader takes
            /// it.
            /// </summary>
            [[nodiscard]] bool takes_typed(std::string_view text) const {
                return mReader == nullptr || mReader->read({text, mTypedPart, mTypedInPicker});
            }

            /// <summary>
            /// Starts the drag of the float field 'id' from 'start' (a drag of another field is forgotten).
            /// </summary>
            void begin_drag(u32 id, f64 start) noexcept;

            /// <summary>
            /// Starts the drag of the integer field 'id' from 'start' (a drag of another field is forgotten).
            /// </summary>
            void begin_drag(u32 id, i64 start) noexcept;

            /// <summary>
            /// True while 'id' is being dragged.
            /// </summary>
            [[nodiscard]] bool dragging(u32 id) const noexcept {
                return id != 0 && mDragOwner == id;
            }

            /// <summary>
            /// The value the current drag of a float field started from.
            /// </summary>
            [[nodiscard]] f64 drag_start() const noexcept {
                return mDragStart;
            }

            /// <summary>
            /// The value the current drag of an integer field started from.
            /// </summary>
            [[nodiscard]] i64 integer_drag_start() const noexcept {
                return mIntegerDragStart;
            }

            /// <summary>
            /// Ends the current drag.
            /// </summary>
            void end_drag() noexcept;

            /// <summary>Releases the value held across a scene change without restoring the old value.</summary>
            void release_held_value() noexcept;

            /// <summary>
            /// Marks text edits begun here as writes to this scene. A nested filter can opt out.
            /// </summary>
            class scene_scope {
                private:
                    edit_session &mSession;
                    bool mPrevious = false;

                public:
                    explicit scene_scope(edit_session &session, bool scene = true) noexcept;
                    ~scene_scope();

                    scene_scope(const scene_scope &) = delete;
                    scene_scope &operator=(const scene_scope &) = delete;
            };

            /// <summary>Discard scene edits only, whether still typing or displaced by another field.</summary>
            void discard_text() noexcept;

            /// <summary>
            /// Notes that a drag writes a value in this frame, 'started' with its first: a number field's, or one of a
            /// surface that keeps its drag itself (the colour picker's, a gradient's handle, a module's
            /// through kit::report_drag).
            /// </summary>
            void report_drag(bool started) noexcept;

            /// <summary>
            /// The number of the drag that wrote a value in this frame; 0 when none did (kit::drag_of_frame).
            /// </summary>
            [[nodiscard]] u64 drag_of_frame() const noexcept;

            /// <summary>
            /// Notes that the left press of this frame, with Shift held, is on the row 'row': released in place it
            /// pastes there (property_row::paste_requested), so no number field takes it for a click that edits.
            /// </summary>
            void press_to_paste(u32 row) noexcept;

            /// <summary>
            /// The row the left button's latest press asks to paste on, through the frame of its release; 0 when that
            /// press was an ordinary one.
            /// </summary>
            [[nodiscard]] u32 paste_row() const noexcept;

            /// <summary>
            /// Forgets the session, the pending slot and the drag; it still follows the same ImGui context. The session
            /// calls it itself when that context is destroyed or another one becomes current (see the header comment).
            /// </summary>
            void reset() noexcept;

        private:
            void clear_owner() noexcept;
            void clear_pending() noexcept;

            /// <summary>
            /// number_press, whatever part of the number the pointer holds.
            /// </summary>
            [[nodiscard]] std::optional<math::vec2> held_press(bool includeHeld) const noexcept;

            /// <summary>
            /// Draws the edit's text with the code ligatures and the accents stored apart on their letters over the
            /// edit ImGui ran (transparent) this frame: at ImGui's text origin ('origin', the frame's corner plus the
            /// padding) less its scroll, the run that holds the caret plain, and the caret where ImGui places it,
            /// while it blinks on. An edit that ended this frame draws its text unscrolled and without a caret, as
            /// ImGui's own last frame of it does.
            /// </summary>
            void draw_shaped(
              const typography &shaper,
              type_role role,
              u32 id,
              const math::vec2 &origin,
              u32 textColour,
              const rect &clip
            ) const;

            /// <summary>
            /// Releases the session at the end of its edit: committed when the buffer differs from the text the edit
            /// started from (and was not cut), else cancelled. The buffer keeps the final text until the next begin().
            /// </summary>
            void finish(edit_result &result);

            /// <summary>
            /// Forgets a session begun in another ImGui context than the current one, and follows the current one: its
            /// shutdown hook replaces the one on the context followed so far.
            /// </summary>
            void follow_context() noexcept;

            /// <summary>
            /// The shutdown hook of the context the session follows: the context is going, so the session forgets its
            /// edit and the context (the hook goes with the context).
            /// </summary>
            static void context_shutdown(ImGuiContext *context, ImGuiContextHook *hook);

            /// <summary>
            /// ImGui's TempInputText over the buffer with a callback, which ImGui's own does not take: it grows the
            /// buffer of an unbounded edit and, with a 'drawer', adds the glyphs of a changed text. 'drawn' says
            /// whether the session draws the text instead of ImGui; it turns true when the changed text needs that.
            /// Returns whether the text changed this frame.
            /// </summary>
            bool input(
              const rect &frame,
              u32 id,
              const char *hiddenLabel,
              i32 flags,
              const typography *drawer,
              type_role role,
              bool &drawn
            );
    };
}
