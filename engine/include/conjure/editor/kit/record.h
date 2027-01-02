#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/tokens.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The frame record (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.10): every kit widget submitted in a frame, in
// submission order, with its kind, ImGui id, key, rectangle, state, the tokens it was drawn with and the text it drew
// (the source text, never the private glyphs of a ligature). Tests compare it against the mockup's geometry; later the
// AI protocol's inspection and an accessibility bridge read it. kit_context keeps one and clears it at every
// begin_frame; clearing keeps the capacity, so steady frames record without allocating.

namespace conjure::editor::kit {

    /// <summary>
    /// The kind of a kit widget. Modules' own widgets are CUSTOM.
    /// </summary>
    enum class widget_kind : u8 {
        CUSTOM = 0,
        BUTTON,
        ICON_BUTTON,
        TOGGLE,
        SEGMENTED,
        CHECKBOX,
        PIN_TOGGLE,
        BADGE,
        DOT,
        LABEL,                  // a text: TEXT is a Windows macro
        SEPARATOR,
        DROPDOWN,
        TEXT_FIELD,
        SEARCH_FIELD,
        NUMBER_FIELD,
        VECTOR_FIELD,
        COLOUR_SWATCH,
        ASSET_SLOT,
        CONTAINER,
        MENU,                   // a menu's title in a menu bar, or a row that opens a submenu
        MENU_ITEM,              // a menu item, in a popup or in a menu bar
        LIST_ROW,               // a row of a popup list
        DIALOG,                 // a modal dialog, recorded as its title row
        TREE_ROW,               // a row of a tree_view
        TABLE_HEADER,           // a header cell of a table_view (its resize handle too)
        TABLE_ROW,              // a row of a table_view
        LOG_ROW,                // a log line of a list_view
        HISTORY_ROW,            // a history entry of a list_view
        EMPTY_STATE,            // an empty_state, recorded with its line
        SECTION,                // a property_section, recorded as its header
        PROPERTY_ROW,           // a property_row, recorded with its label
        PROPERTY_GROUP,         // a property_group, recorded as its row
        OVERLAY,                // an overlay_card, a banner or a cut property label shown whole over its row
        PICTURE,                // a picture
        GRID_TILE,              // a tile of a grid_view
        PROGRESS,               // a progress bar, recorded with its label
        SPARKLINE,              // a sparkline, recorded with its label
        COLOUR_PICKER,          // a colour picker, recorded as its frame
        COLOUR_SLIDER,          // a picker's saturation and value area, a hue or alpha strip, a gradient's bar
        GRADIENT,               // a gradient stop editor, recorded as its frame
        GRADIENT_STOP,          // a stop's handle under a gradient's bar
        NAV_ROW,                // one page in the list at a settings window's left
        CHOICE_CARD,            // a choice shown as a card with a picture
        COUNT
    };

    /// <summary>
    /// The kind's name in snake case ("icon_button"); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(widget_kind kind) noexcept;

    /// <summary>
    /// What a recorded widget reported in its frame.
    /// </summary>
    enum class item_state_flags : u8 {
        NONE = 0,
        INTERACTIVE = 1 << 0,   // it ran ButtonBehavior
        VISIBLE = 1 << 1,       // ImGui did not clip it
        HOVERED = 1 << 2,
        HELD = 1 << 3,
        PRESSED = 1 << 4,
        FOCUSED = 1 << 5,       // the navigation focus is on it
        DISABLED = 1 << 6       // submitted inside a disabled_scope
    };
    CONJURE_ENUM_FLAGS(item_state_flags);

    /// <summary>
    /// One recorded widget. The key and text live in the record (key_of, text_of).
    /// </summary>
    struct record_item {
        widget_kind kind = widget_kind::CUSTOM;
        u32 id = 0;                                 // the ImGui id (0 when it has none)
        rect bounds = {};
        item_state_flags state = item_state_flags::NONE;
        colour_token fill = colour_token::CLEAR;    // the tokens it says it was drawn with (widget_scope::describe)
        colour_token line = colour_token::CLEAR;
        colour_token text = colour_token::CLEAR;
        type_role role = type_role::BODY;
        u32 keyOffset = 0;
        u32 keyLength = 0;
        u32 textOffset = 0;
        u32 textLength = 0;
        bool textWhole = false;                     // it shows every one of its texts, none cut with an ellipsis

        /// <summary>
        /// True when 'state' holds every bit of 'flag'.
        /// </summary>
        [[nodiscard]] bool has(item_state_flags flag) const noexcept {
            return (state & flag) == flag;
        }
    };

    /// <summary>
    /// The index frame_record::add returns when it records nothing.
    /// </summary>
    inline constexpr u32 NO_RECORD_ITEM = 0xFFFFFFFFu;

    /// <summary>
    /// The widgets of one frame.
    /// </summary>
    class CONJURE_API frame_record {
        private:
            std::vector<record_item> mItems = {};
            std::string mStrings = {};          // every key and text, back to back
            u64 mFrame = 0;
            bool mEnabled = true;

        public:
            frame_record();
            ~frame_record();

            frame_record(const frame_record &) = delete;
            frame_record &operator=(const frame_record &) = delete;
            frame_record(frame_record &&) noexcept = default;
            frame_record &operator=(frame_record &&) noexcept = default;

        public:
            /// <summary>
            /// Forgets the previous frame's items (keeping the memory) and starts frame 'frame'.
            /// </summary>
            void begin_frame(u64 frame) noexcept;

            /// <summary>
            /// Records a widget with its key; returns its index, or NO_RECORD_ITEM while recording is disabled.
            /// </summary>
            u32 add(const record_item &item, std::string_view key);

            /// <summary>
            /// Appends a text the widget at 'index' drew; a second text is joined to the first with one space
            /// ("Snap 0.5"). 'whole' says that a person can read all of it: false for a cut text and for a name that is
            /// only recorded. Nothing for NO_RECORD_ITEM or an index past the end.
            /// </summary>
            void append_text(u32 index, std::string_view text, bool whole = false);

            /// <summary>
            /// Replaces the item's state and drawing tokens (the widget knows them only after it ran its behaviour).
            /// </summary>
            void update(u32 index, const record_item &item) noexcept;

            /// <summary>
            /// Every widget recorded this frame, in submission order. Valid until the next add() or begin_frame().
            /// </summary>
            [[nodiscard]] std::span<const record_item> items() const noexcept {
                return mItems;
            }

            /// <summary>
            /// The key 'item' was recorded with, read at the item's offsets in this record's strings: a view valid
            /// until the next add(), append_text() or begin_frame(). For an item of this record's current frame (as
            /// items(), find() and find_id() return them); empty when the offsets lie past the strings.
            /// </summary>
            [[nodiscard]] std::string_view key_of(const record_item &item) const noexcept;

            /// <summary>
            /// The texts the widget drew, joined by one space ("Snap 0.5"); empty when it drew none. A view, valid and
            /// read as key_of()'s.
            /// </summary>
            [[nodiscard]] std::string_view text_of(const record_item &item) const noexcept;

            /// <summary>
            /// The first item with this key; nullptr when none.
            /// </summary>
            [[nodiscard]] const record_item *find(std::string_view key) const noexcept;

            /// <summary>
            /// The first item with this ImGui id; nullptr when none (or for id 0).
            /// </summary>
            [[nodiscard]] const record_item *find_id(u32 id) const noexcept;

            /// <summary>
            /// How many items of a kind the frame recorded.
            /// </summary>
            [[nodiscard]] usize count(widget_kind kind) const noexcept;

            /// <summary>
            /// The frame begin_frame() last started.
            /// </summary>
            [[nodiscard]] u64 frame() const noexcept {
                return mFrame;
            }

            /// <summary>
            /// Turns recording on or off (on by default); off, add() records nothing and returns NO_RECORD_ITEM.
            /// </summary>
            void set_enabled(bool enabled) noexcept {
                mEnabled = enabled;
            }

            /// <summary>
            /// True while add() records (set_enabled).
            /// </summary>
            [[nodiscard]] bool enabled() const noexcept {
                return mEnabled;
            }
    };
}
