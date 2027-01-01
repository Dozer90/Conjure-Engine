#pragma once

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/platform/key.h"

#include <string>
#include <string_view>

// The widget authoring API (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.4), used by the kit's own widgets and by
// modules alike. Every widget has four parts: a props struct, a pure measure, a draw through a widget_scope, and a free
// function that ties them together.
//
// - a props struct (what to show),
// - a pure measure(props, text_metrics) that returns its size and needs no ImGui (tests inject fixed_text_metrics),
// - a draw(widget_scope &, props) that paints it through the scope's painter and returns what happened,
// - and a free function that ties them together; submit() is that function for any widget with the two overloads:
//
//   struct swatch_props { colour_token colour = colour_token::ACCENT; std::string_view label = {}; };
//   math::vec2 measure(const swatch_props &props, const text_metrics &metrics) noexcept;
//   bool draw(widget_scope &scope, const swatch_props &props);
//   bool swatch(std::string_view key, const swatch_props &props) {
//       return submit(key, props, widget_options{widget_kind::CUSTOM});
//   }
//
// A widget_scope takes a rectangle from the current layout position (ImGui's cursor) or an explicit one, registers its
// id as the kit's own submission (ItemSize, ItemAdd: the stock-item counter does not count it), runs ButtonBehavior
// when it is interactive, records the widget in the frame record and reports hovered, held, pressed, focused,
// disabled and visible. It draws nothing itself. Keys hash like ImGui labels (in the current id stack), so an
// interactive widget needs a key that is unique in its window; an empty key on an interactive widget asserts.
//
// Every function here runs inside an ImGui frame and a window, with a current kit context. Main thread only.

namespace conjure::editor::kit {

    /*-----------------------------------------------------------------------*/
    // Options and results

    /// <summary>
    /// The mouse buttons an interactive widget answers to (ButtonBehavior's).
    /// </summary>
    enum class mouse_button_flags : u8 {
        NONE = 0,
        LEFT = 1 << 0,
        RIGHT = 1 << 1,
        MIDDLE = 1 << 2,
        ALL = LEFT | RIGHT | MIDDLE
    };
    CONJURE_ENUM_FLAGS(mouse_button_flags);

    /// <summary>
    /// How a widget takes part in ImGui's behaviour.
    /// </summary>
    struct widget_options {
        widget_kind kind = widget_kind::CUSTOM;
        bool interactive = true;        // runs ButtonBehavior (hover, hold, press); false: hover and visibility only
        bool hoverable = true;          // a passive widget tests the hover (false: never hovered, so a composite's
                                        // frame never takes the hover from the widgets inside it)
        bool focusable = true;          // keyboard navigation (arrows, Tab) may focus it
        bool typed = false;             // Tab starts its text edit, as a click would, instead of only focusing it
        bool allowOverlap = false;      // a later item may take the hover over it (header actions), passive or not
        bool pressOnClick = false;      // pressed when the button goes down, not when it is released over the item
        bool repeat = false;            // held, it presses again at the key-repeat rate
        mouse_button_flags buttons = mouse_button_flags::LEFT;  // the buttons that hold and press it (NONE: LEFT); a
                                                                // picture's input surface takes all three
    };

    /// <summary>
    /// What a field shows about its value: PERSISTED (a persist edge plus a 1 px persistSoft ring outside: the value
    /// survives Stop), INVALID (an error edge), READ_ONLY (no fill, muted text; it can be selected and copied, never
    /// changed), MIXED (the values of a multiple selection differ: a faint dash where the value's text starts instead
    /// of a value; a text edit starts from an empty text, a number's from the dash that stands for each one's own value
    /// (fields.h), so Enter on it changes nothing, and a drag starts from the value the field is given). Fields take
    /// them in their props; a property row gives its own (property_row's field_marks()). Here rather than in fields.h
    /// because dropdowns (controls.h) take them too.
    /// </summary>
    enum class field_mark_flags : u8 {
        NONE = 0,
        PERSISTED = 1 << 0,
        INVALID = 1 << 1,
        READ_ONLY = 1 << 2,
        MIXED = 1 << 3
    };
    CONJURE_ENUM_FLAGS(field_mark_flags);

    /// <summary>
    /// What a text, number or vector field reports in a frame, which feeds the undo stack's coalescing: started (an
    /// edit began), changed (the edit text changed), committed (the edit ended with a new value) or cancelled (it ended
    /// without one, Escape or the same text). submitted is true when Enter (or the keypad's) ended the edit, committed
    /// or not: a form submits on it, as ImGui's EnterReturnsTrue did. refused, of a number field alone, is a
    /// cancelled edit whose text was no number, and no sum, that the field's type holds.
    /// </summary>
    struct edit_result {
        bool started = false;
        bool changed = false;
        bool committed = false;
        bool cancelled = false;
        bool submitted = false;
        bool refused = false;

        [[nodiscard]] bool operator==(const edit_result &) const = default;
    };

    /// <summary>
    /// Which drag wrote a value in this frame: the same number, never 0, in each frame of one drag of a number, a
    /// vector's component, a colour picker's surface, a gradient's handle (a keyboard tweak, a held arrow key and the
    /// Escape that puts the start back included) or a caller's own (report_drag), another for the next drag. 0 when
    /// none did: every other edit is written once, in the frame it ends. A caller that records each write joins those
    /// of one number into one undo step. 0 without a current kit context.
    /// </summary>
    [[nodiscard]] CONJURE_API u64 drag_of_frame() noexcept;

    /// <summary>
    /// Says that a drag of the caller's own writes a value in this frame, as the kit's fields do for theirs: 'starts'
    /// with its first write, which gives it a number of its own (drag_of_frame), and false with each later one, the
    /// Escape that puts the start back included. A widget or a module's drawer that writes while the pointer or a key
    /// is held calls it in each frame it writes, so the whole drag is one undo step. Nothing without a current kit
    /// context.
    /// </summary>
    CONJURE_API void report_drag(bool starts) noexcept;

    /// <summary>
    /// The id a widget of this key gets in the current window and id stack (the id ImGui would give a label); 0 for an
    /// empty key, as a widget_scope of an empty key has no id.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 widget_id(std::string_view key);

    /// <summary>
    /// The id a text field of this key gets: its hidden label "##key", which TempInputText rehashes, so the field and
    /// its edit share one id (phase 0 memo, correction 2). Tests address fields through it.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 field_id(std::string_view key);

    /// <summary>
    /// The current layout position in screen pixels (ImGui's cursor).
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 layout_cursor();

    /// <summary>
    /// The width left on the current line of the window's layout, in pixels.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 available_width();

    /// <summary>
    /// The width left on the current line and the height left below the layout cursor in the window's content region,
    /// in pixels (a picture that fills the rest of its panel).
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 available_size();

    /// <summary>
    /// The layout cursor of the current window as its last item left it: the position and the line state ImGui keeps
    /// for the next item. A composite widget (a vector field, a segmented control) or a container places its parts at
    /// explicit rectangles, each of which moves the cursor; it saves the state after taking its own rectangle and puts
    /// it back when it closes, so what follows is laid out as if the composite were one item.
    /// </summary>
    struct layout_state {
        math::vec2 cursor = math::vec2(0.0f, 0.0f);
        math::vec2 previousLine = math::vec2(0.0f, 0.0f);
        math::vec2 previousLineSize = math::vec2(0.0f, 0.0f);
        math::vec2 currentLineSize = math::vec2(0.0f, 0.0f);
        f32 previousBaseline = 0.0f;
        f32 currentBaseline = 0.0f;
        bool sameLine = false;
        bool setPosition = false;

        [[nodiscard]] bool operator==(const layout_state &) const = default;
    };

    /// <summary>
    /// The current window's layout_state.
    /// </summary>
    [[nodiscard]] CONJURE_API layout_state save_layout_state();

    /// <summary>
    /// Puts the current window's layout cursor back to a saved state (of the same window, in the same frame).
    /// </summary>
    CONJURE_API void restore_layout_state(const layout_state &state);

    /// <summary>
    /// Saves the layout state when made and restores it when it ends. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API layout_guard final {
        private:
            layout_state mState = {};

        public:
            layout_guard();
            ~layout_guard();

            layout_guard(const layout_guard &) = delete;
            layout_guard &operator=(const layout_guard &) = delete;
            layout_guard(layout_guard &&) = delete;
            layout_guard &operator=(layout_guard &&) = delete;
    };

    /*-----------------------------------------------------------------------*/
    // Layout hosts

    /// <summary>
    /// A container that places the widgets submitted inside it (toolbar_strip, toolbar_group): while it is the
    /// current kit context's host, a widget_scope of a measured size asks it for its rectangle instead of taking one
    /// at ImGui's cursor. A widget given an explicit rectangle never asks.
    /// </summary>
    class CONJURE_API layout_host {
        public:
            layout_host();
            virtual ~layout_host();

            layout_host(const layout_host &) = delete;
            layout_host &operator=(const layout_host &) = delete;
            layout_host(layout_host &&) = delete;
            layout_host &operator=(layout_host &&) = delete;

        public:
            /// <summary>
            /// The rectangle of the next widget, measured at 'size'; the host advances past it.
            /// </summary>
            [[nodiscard]] virtual rect place(const math::vec2 &size) = 0;
    };

    /*-----------------------------------------------------------------------*/
    // State previews

    /// <summary>
    /// The states a state_preview_scope can show: hovered, held and focused.
    /// </summary>
    inline constexpr item_state_flags PREVIEWABLE_STATES =
      item_state_flags::HOVERED | item_state_flags::HELD | item_state_flags::FOCUSED;

    /// <summary>
    /// Shows the widgets submitted inside it in a state they are not in, for its lifetime: the Widget gallery draws
    /// its hover, held and focus samples with it (3.16.12, the undrawn states). Only the look changes
    /// (widget_scope::look()); behaviour, the frame record's state and what the widgets return keep their real
    /// state. Flags outside PREVIEWABLE_STATES are ignored; nested scopes add up. Needs a current kit context.
    /// </summary>
    class CONJURE_API state_preview_scope final {
        private:
            item_state_flags mPrevious = item_state_flags::NONE;

        public:
            /// <summary>
            /// Adds 'look' (its PREVIEWABLE_STATES) to the states the current kit context's widgets are drawn in.
            /// </summary>
            explicit state_preview_scope(item_state_flags look);
            ~state_preview_scope();

            state_preview_scope(const state_preview_scope &) = delete;
            state_preview_scope &operator=(const state_preview_scope &) = delete;
            state_preview_scope(state_preview_scope &&) = delete;
            state_preview_scope &operator=(state_preview_scope &&) = delete;
    };

    /*-----------------------------------------------------------------------*/
    // widget_scope

    /// <summary>
    /// One widget's registration, behaviour and record for its lifetime. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API widget_scope final {
        private:
            kit_context *mKit = nullptr;
            rect mBounds = {};
            u32 mId = 0;
            u32 mRecordItem = NO_RECORD_ITEM;
            widget_kind mKind = widget_kind::CUSTOM;
            item_state_flags mState = item_state_flags::NONE;
            item_state_flags mLook = item_state_flags::NONE;    // mState plus a state_preview_scope's states
            colour_token mFill = colour_token::CLEAR;
            colour_token mLine = colour_token::CLEAR;
            colour_token mText = colour_token::CLEAR;
            type_role mRole = type_role::BODY;

        public:
            /// <summary>
            /// A widget of 'size' at the current layout position, or where the current layout_host places it; the
            /// layout advances past it.
            /// </summary>
            widget_scope(std::string_view key, const math::vec2 &size, const widget_options &options = {});

            /// <summary>
            /// A widget at an explicit rectangle (from a row_layout arrangement); the layout cursor ends below it.
            /// </summary>
            widget_scope(std::string_view key, const rect &bounds, const widget_options &options = {});

            /// <summary>
            /// Writes the widget's final state and drawing tokens to its record.
            /// </summary>
            ~widget_scope();

            widget_scope(const widget_scope &) = delete;
            widget_scope &operator=(const widget_scope &) = delete;
            widget_scope(widget_scope &&) = delete;
            widget_scope &operator=(widget_scope &&) = delete;

        public:
            /// <summary>
            /// The widget's ImGui id, its key hashed in the current id stack; 0 for an empty key.
            /// </summary>
            [[nodiscard]] u32 id() const noexcept {
                return mId;
            }

            /// <summary>
            /// The rectangle the widget occupies, in screen pixels.
            /// </summary>
            [[nodiscard]] const rect &bounds() const noexcept {
                return mBounds;
            }

            /// <summary>
            /// What the widget is (widget_options::kind), as the frame record keeps it.
            /// </summary>
            [[nodiscard]] widget_kind kind() const noexcept {
                return mKind;
            }

            /// <summary>
            /// True while the mouse is over the widget and ImGui lets it take the hover; never while disabled.
            /// </summary>
            [[nodiscard]] bool hovered() const noexcept {
                return has(item_state_flags::HOVERED);
            }

            /// <summary>
            /// True while the widget is held: the mouse button went down on it and is still down, or a key activation
            /// (Space) holds it.
            /// </summary>
            [[nodiscard]] bool held() const noexcept {
                return has(item_state_flags::HELD);
            }

            /// <summary>
            /// True in the frame the widget was pressed: a click (released on it, or pressed with pressOnClick),
            /// Space or Enter while it has the navigation focus, or ImGui::ActivateItemByID.
            /// </summary>
            [[nodiscard]] bool pressed() const noexcept {
                return has(item_state_flags::PRESSED);
            }

            /// <summary>
            /// True while the navigation focus is on the widget.
            /// </summary>
            [[nodiscard]] bool focused() const noexcept {
                return has(item_state_flags::FOCUSED);
            }

            /// <summary>
            /// True inside an enabled disabled_scope. A disabled widget is never hovered, held or pressed, neither by
            /// the mouse nor by keyboard navigation (Space, Enter) or ImGui::ActivateItemByID.
            /// </summary>
            [[nodiscard]] bool disabled() const noexcept {
                return has(item_state_flags::DISABLED);
            }

            /// <summary>
            /// False when ImGui clipped the widget: draw() may skip painting then.
            /// </summary>
            [[nodiscard]] bool visible() const noexcept {
                return has(item_state_flags::VISIBLE);
            }

            /// <summary>
            /// The state the widget is drawn in: its real state plus the states a state_preview_scope shows. Widgets
            /// choose their colours from it and act on the real state (hovered(), held(), pressed()).
            /// </summary>
            [[nodiscard]] item_state_flags look() const noexcept {
                return mLook;
            }

            /// <summary>
            /// True when look() holds the flag.
            /// </summary>
            [[nodiscard]] bool shows(item_state_flags flag) const noexcept {
                return (mLook & flag) == flag;
            }

            /// <summary>
            /// The index of the widget's frame record item (NO_RECORD_ITEM while recording is off).
            /// </summary>
            [[nodiscard]] u32 record_index() const noexcept {
                return mRecordItem;
            }

            /// <summary>
            /// A painter over the current window's draw list whose texts are recorded to this widget.
            /// </summary>
            [[nodiscard]] painter paint() const;

            /// <summary>
            /// Records the tokens and role the widget was drawn with (the conformance tests compare them).
            /// </summary>
            void describe(colour_token fill, colour_token line, colour_token text, type_role role) noexcept;

            /// <summary>
            /// The tokens of the kit context the widget belongs to.
            /// </summary>
            [[nodiscard]] const token_set &tokens() const noexcept;

            /// <summary>
            /// The kit context the widget belongs to (the current one when it opened).
            /// </summary>
            [[nodiscard]] kit_context &kit() const noexcept {
                return *mKit;
            }

        private:
            [[nodiscard]] bool has(item_state_flags flag) const noexcept {
                return (mState & flag) == flag;
            }

            void open(std::string_view key, const rect &bounds, const widget_options &options);
    };

    /*-----------------------------------------------------------------------*/
    // Scopes

    /// <summary>
    /// Pushes a key (or an index) on ImGui's id stack for its lifetime, so widgets inside get distinct ids. A key
    /// hashes as an ImGui label does; an empty one asserts (in a build without asserts it pushes what ImGui's empty
    /// label does, the current seed). An index hashes as data, its eight bytes.
    /// </summary>
    class CONJURE_API id_scope final {
        public:
            /// <summary>
            /// Pushes 'key', hashed as an ImGui label is; an empty key asserts.
            /// </summary>
            explicit id_scope(std::string_view key);

            /// <summary>
            /// Pushes 'index', hashed as its eight bytes of data.
            /// </summary>
            explicit id_scope(u64 index);

            ~id_scope();

            id_scope(const id_scope &) = delete;
            id_scope &operator=(const id_scope &) = delete;
            id_scope(id_scope &&) = delete;
            id_scope &operator=(id_scope &&) = delete;
    };

    /// <summary>
    /// Disables the widgets inside for its lifetime (ImGui's disabled stack) when 'disabled' is true. ImGui's own
    /// dimming is off inside it (DisabledAlpha 1): the kit's widgets draw the disabled look themselves, content in
    /// faint (3.16.2).
    /// </summary>
    class CONJURE_API disabled_scope final {
        private:
            bool mDisabled = false;

        public:
            /// <summary>
            /// Disables the widgets inside when 'disabled' is true; does nothing otherwise.
            /// </summary>
            explicit disabled_scope(bool disabled = true);
            ~disabled_scope();

            disabled_scope(const disabled_scope &) = delete;
            disabled_scope &operator=(const disabled_scope &) = delete;
            disabled_scope(disabled_scope &&) = delete;
            disabled_scope &operator=(disabled_scope &&) = delete;
    };

    /// <summary>
    /// True while the widgets being submitted are disabled (inside an enabled disabled_scope or ImGui's own).
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_disabled();

    /*-----------------------------------------------------------------------*/
    // Keyboard shortcuts

    /// <summary>
    /// Who a shortcut answers to: FOCUSED, only while the window submitting it (or one of its children) has the
    /// keyboard focus; GLOBAL, whatever has the focus, unless an item or window that claimed the same keys has it (a
    /// text field being edited keeps Ctrl+Z for its own undo).
    /// </summary>
    enum class shortcut_route : u8 {
        FOCUSED = 0,
        GLOBAL
    };

    /// <summary>
    /// "focused", "global"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(shortcut_route route) noexcept;

    /// <summary>
    /// True in the frame the key (the engine's key vocabulary, platform/key.h) is pressed with exactly these modifiers
    /// held (CONTROL, SHIFT, ALT and SUPER; CONTROL is Cmd on macOS, as ImGui swaps them there; CAPS_LOCK and NUM_LOCK
    /// are no part of a shortcut and are ignored), when the route lets this submission have it (ImGui's Shortcut and
    /// its routing). Submit it every frame, pressed or not: a route is honoured from the frame after it is claimed.
    /// False for a key ImGui has none for (key::UNKNOWN, F25), and outside an ImGui frame.
    /// </summary>
    [[nodiscard]] CONJURE_API bool shortcut(
      platform::key key,
      platform::key_modifier_flags modifiers = platform::key_modifier_flags::NONE,
      shortcut_route route = shortcut_route::FOCUSED
    );

    /*-----------------------------------------------------------------------*/
    // The clipboard and the window's state

    /// <summary>
    /// Puts 'text' (UTF-8) on the clipboard through ImGui's platform hook, which the engine's ImGui layer routes to the
    /// window's clipboard (the Inspector's Copy as JSON). Nothing outside an ImGui frame.
    /// </summary>
    CONJURE_API void set_clipboard_text(std::string_view text);

    /// <summary>
    /// The clipboard's text (UTF-8) through the same hook; empty where it holds none, and outside an ImGui frame. It
    /// asks the system, so read it when a person pastes or opens a menu that offers it, never every frame.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string clipboard_text();

    /// <summary>
    /// A value the current window keeps across frames under 'key' in the current id stack (ImGui's per-window state
    /// storage, where sections and groups keep their open state): what a widget remembers of its own, such as the
    /// Euler angles a rotation field shows. 'fallback' until a value is stored; an empty key stores nothing and reads
    /// the fallback. Inside an ImGui window.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 stored_f32(std::string_view key, f32 fallback = 0.0f);

    /// <summary>
    /// Stores a value stored_f32 reads back under 'key' in the current id stack.
    /// </summary>
    CONJURE_API void store_f32(std::string_view key, f32 value);

    /// <summary>
    /// A flag the current window keeps across frames under 'key' (stored_f32's storage); 'fallback' until one is
    /// stored.
    /// </summary>
    [[nodiscard]] CONJURE_API bool stored_bool(std::string_view key, bool fallback = false);

    /// <summary>
    /// Stores a flag stored_bool reads back under 'key' in the current id stack.
    /// </summary>
    CONJURE_API void store_bool(std::string_view key, bool value);

    /*-----------------------------------------------------------------------*/
    // The widget pattern

    /// <summary>
    /// The current kit context; asserts there is one.
    /// </summary>
    [[nodiscard]] CONJURE_API kit_context &require_kit();

    /// <summary>
    /// Measures a widget with the current kit context's metrics, takes a slot of that size at the layout position,
    /// opens its widget_scope and draws it: the free function of the widget pattern for any props type with a
    /// measure(props, text_metrics) and a draw(widget_scope &, props), found by argument-dependent lookup.
    /// </summary>
    template <typename PropsType>
    decltype(auto) submit(std::string_view key, const PropsType &props, const widget_options &options = {}) {
        const math::vec2 size = measure(props, require_kit().metrics());
        widget_scope scope(key, size, options);
        return draw(scope, props);
    }
}
