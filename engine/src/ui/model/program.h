#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The compiled form of a UI document (docs/design/19_ui_system.md 18.5): what the importer writes as the cooked
// payload and the runtime reads. Model code: only core types here; the folder includes only core, yyjson and core-only
// UI headers (D33). The enumerations that mirror the public ones (program_kind and ui::value_kind, program_direction
// and ui::member_direction) are pinned to them in ui_document.cpp.
//
// Indices, not ids, link the tables: nodes are in pre-order (index 0 is the root). Contract properties take member
// indices 0..P-1 in member-id order and the listed members of the exposed elements P..P+S-1, element by element in
// member-id order, which are their store slots; events take P+S..P+S+E-1 in member-id order.

namespace conjure::ui::detail {

    /// <summary>
    /// The version of the cooked program (the UI document type's asset_type_desc::version).
    /// </summary>
    inline constexpr u32 PROGRAM_VERSION = 4;

    /// <summary>
    /// The index that names no node, member or binding in a program.
    /// </summary>
    inline constexpr u16 PROGRAM_NONE = 0xFFFF;

    /// <summary>
    /// A STRING property's capacity when it gives no maxBytes, and the most any STRING may hold (the values of
    /// ui::DEFAULT_STRING_CAPACITY and ui::MAX_STRING_BYTES, pinned to them in ui_document.cpp).
    /// </summary>
    inline constexpr u32 PROGRAM_STRING_CAPACITY = 256;
    inline constexpr u32 PROGRAM_STRING_MAX_BYTES = 64u * 1024u;

    /// <summary>
    /// A LIST property's starting capacity in rows when it gives no maxRows, and the most any LIST may hold (5.1).
    /// </summary>
    inline constexpr u32 PROGRAM_LIST_CAPACITY = 64;
    inline constexpr u32 PROGRAM_LIST_MAX_ROWS = 65536;

    /// <summary>
    /// The most arguments a LOCALISED_TEXT value carries (7.2).
    /// </summary>
    inline constexpr usize PROGRAM_TEXT_MAX_ARGUMENTS = 4;

    /// <summary>
    /// The longest string-table key a LOCALISED_TEXT value names, in bytes.
    /// </summary>
    inline constexpr usize PROGRAM_TEXT_KEY_MAX_BYTES = 1024;

    /// <summary>
    /// The most enums and records a contract declares, values an enum has and fields a record has.
    /// </summary>
    inline constexpr usize PROGRAM_MAX_ENUMS = 1024;
    inline constexpr usize PROGRAM_MAX_RECORDS = 1024;
    inline constexpr usize PROGRAM_MAX_ENUM_VALUES = 1024;
    inline constexpr usize PROGRAM_MAX_RECORD_FIELDS = 256;

    /// <summary>
    /// The value kinds of a member; the values equal ui::value_kind's.
    /// </summary>
    enum class program_kind : u8 {
        BOOL,
        INT,
        FLOAT,
        ENUM,
        COLOUR,
        STRING,
        LOCALISED_TEXT,
        ASSET,
        ID,
        DATETIME,
        ANCHOR,
        RECORD,
        LIST,
        DURATION
    };

    /// <summary>
    /// The number of program_kind's values.
    /// </summary>
    inline constexpr u8 PROGRAM_KIND_COUNT = 14;

    /// <summary>
    /// A contract property's direction; the values equal ui::member_direction's.
    /// </summary>
    enum class program_direction : u8 {
        SHARED,
        INPUT,
        OUTPUT
    };

    /// <summary>
    /// What an ASSET member may name ("assetType"); ANY when the document does not say.
    /// </summary>
    enum class program_asset_type : u8 {
        ANY,
        IMAGE,
        DOCUMENT,
        AUDIO,
        FONT
    };

    /// <summary>
    /// A literal: a default, or a value a converter produces. What each kind uses:
    ///
    ///   BOOL, INT           'integer'
    ///   ENUM                'integer', the value's place in its enum's declaration
    ///   FLOAT               numbers[0]
    ///   COLOUR              all four numbers, linear RGBA
    ///   STRING              'text'
    ///   LOCALISED_TEXT      'text', the string table's key ("" for the empty text); 'names' and 'items', its
    ///                       arguments, each an INT, a FLOAT, a STRING, a DATETIME or a DURATION
    ///   ASSET               'asset' (null for none), with its path as written in 'text'
    ///   ID                  'wide'
    ///   DATETIME, DURATION  'wide', signed milliseconds in two's complement (program_milliseconds)
    ///   ANCHOR              nothing: a document writes no anchor
    ///   RECORD              'items', a value per field in declaration order
    ///   LIST                'items', its rows, each a RECORD
    /// </summary>
    struct program_value {
        program_kind kind = program_kind::BOOL;
        i32 integer = 0;
        std::array<f32, 4> numbers = {};
        std::string text = {};
        core::uuid asset = {};
        u64 wide = 0;
        std::vector<std::string> names = {};
        std::vector<program_value> items = {};

        [[nodiscard]] bool operator==(const program_value &) const = default;
    };

    /// <summary>
    /// A DATETIME value's milliseconds since 1970-01-01T00:00:00Z, or a DURATION's.
    /// </summary>
    [[nodiscard]] constexpr i64 program_milliseconds(const program_value &value) noexcept {
        return static_cast<i64>(value.wide);
    }

    /// <summary>
    /// An enum of the contract: a value is stored as its place in 'values'.
    /// </summary>
    struct program_enum {
        std::string name = {};
        std::vector<std::string> values = {};

        [[nodiscard]] bool operator==(const program_enum &) const = default;
    };

    /// <summary>
    /// One field of a record: any kind but ANCHOR, RECORD and LIST. A row that leaves the field out takes its default.
    /// </summary>
    struct program_field {
        u32 id = 0;                             // unique in its record
        std::string name = {};
        program_kind kind = program_kind::BOOL;
        u16 type = PROGRAM_NONE;                // ENUM: its index in the contract's enums
        program_asset_type assetType = program_asset_type::ANY;     // ASSET
        program_value defaultValue = {};

        [[nodiscard]] bool operator==(const program_field &) const = default;
    };

    /// <summary>
    /// A record of the contract: the type of a RECORD member and of a LIST's rows.
    /// </summary>
    struct program_record {
        std::string name = {};
        u16 key = PROGRAM_NONE;                 // the index of the field that tells rows apart; a LIST's record has one
        std::vector<program_field> fields = {}; // in declaration order

        [[nodiscard]] bool operator==(const program_record &) const = default;
    };

    struct program_property {
        u32 id = 0;
        std::string name = {};
        program_kind kind = program_kind::BOOL;
        program_direction direction = program_direction::SHARED;
        u16 type = PROGRAM_NONE;                // ENUM: its index in the enums; RECORD and LIST: in the records
        program_asset_type assetType = program_asset_type::ANY;     // ASSET
        u32 maxBytes = 0;                       // STRING: the store's capacity in bytes; 0 for other kinds
        u32 maxRows = 0;                        // LIST: the store's first capacity in rows; 0 for other kinds
        program_value defaultValue = {};

        [[nodiscard]] bool operator==(const program_property &) const = default;
    };

    struct program_event {
        u32 id = 0;
        std::string name = {};

        [[nodiscard]] bool operator==(const program_event &) const = default;
    };

    /// <summary>
    /// What game code may read and write of an exposed element (7.1). Exposing VALUE is reserved for a
    /// later version, including on sliders whose value can already be bound.
    /// </summary>
    enum class element_member : u8 {
        VISIBLE,
        ENABLED,
        LABEL_TEXT,
        COLOUR,
        IMAGE,
        VALUE
    };

    /// <summary>
    /// The number of element_member's values.
    /// </summary>
    inline constexpr u8 ELEMENT_MEMBER_COUNT = 6;

    /// <summary>
    /// element_member's names as documents write them, in its order.
    /// </summary>
    inline constexpr std::array<std::string_view, ELEMENT_MEMBER_COUNT> ELEMENT_MEMBER_NAMES = {
      "visible", "enabled", "text", "colour", "image", "value"
    };

    /// <summary>
    /// A node Game code reaches, under a name that stays when the node is renamed or moved.
    /// </summary>
    struct program_element {
        u32 id = 0;
        std::string name = {};
        u16 node = PROGRAM_NONE;                    // the node's index in the program
        std::vector<element_member> members = {};   // each once, in element_member's order

        [[nodiscard]] bool operator==(const program_element &) const = default;
    };

    /// <summary>
    /// The exposed contract: the types it declares, properties, events and elements, each in member-id order, and the
    /// hash of 7.5.
    /// </summary>
    struct program_contract {
        std::string name = {};
        std::vector<program_enum> enums = {};
        std::vector<program_record> records = {};
        std::vector<program_property> properties = {};
        std::vector<program_event> events = {};
        std::vector<program_element> elements = {};
        u64 hash = 0;

        [[nodiscard]] bool operator==(const program_contract &) const = default;

        /// <summary>
        /// The member index of the first event: past the properties and the elements' listed members.
        /// </summary>
        [[nodiscard]] usize first_event() const noexcept;

        /// <summary>
        /// The member index of a property or event of that name, or PROGRAM_NONE.
        /// </summary>
        [[nodiscard]] u16 find(std::string_view memberName) const noexcept;
    };

    /// <summary>
    /// How deep nodes nest, the most columns a grid has, and the most a skew turns an axis, in degrees.
    /// </summary>
    inline constexpr u32 PROGRAM_MAX_DEPTH = 64;
    inline constexpr u32 PROGRAM_MAX_GRID_COLUMNS = 1024;
    inline constexpr f32 PROGRAM_MAX_SKEW = 80.0f;

    enum class node_type : u8 {
        PANEL,
        IMAGE,
        LABEL,
        BUTTON
    };

    /// <summary>
    /// Where a container puts a child across its axis (11.2). INHERIT is a child with no "align" of its own: it takes
    /// the container's, which is STRETCH where the document says nothing.
    /// </summary>
    enum class child_align : u8 {
        INHERIT,
        START,
        CENTRE,
        END,
        STRETCH
    };

    /// <summary>
    /// The smallest and the largest "weight" of a FILL size: a sum of weights, a share by one and a length divided by
    /// one stay far inside an f32.
    /// </summary>
    inline constexpr f32 PROGRAM_MIN_WEIGHT = 1.0e-6f;
    inline constexpr f32 PROGRAM_MAX_WEIGHT = 1.0e6f;

    /// <summary>
    /// One axis of a node's placement (11.1). POINT: the pivot sits at 'anchor' (a fraction of the parent's content
    /// rectangle) plus 'position'; the size is FIXED 'sizeValue' or FIT, clamped to [sizeMin, sizeMax]. STRETCH: the
    /// element spans anchor..anchorEnd less the insets, clamped to [sizeMin, sizeMax] about the pivot. A child its
    /// container arranges (arranges_children) uses the size fields and 'align' alone. Lengths are reference units.
    /// </summary>
    struct axis_placement {
        enum class mode : u8 {
            POINT,
            STRETCH
        };
        enum class size_mode : u8 {
            FIT,
            FIXED,
            FILL        // in a container: a share of what the other children leave, by 'weight'
        };

        mode placement = mode::STRETCH;
        size_mode size = size_mode::FIT;        // POINT, or in a container
        child_align align = child_align::INHERIT;       // in a container
        f32 anchor = 0.0f;                      // POINT: the anchor; STRETCH: the start
        f32 anchorEnd = 1.0f;                   // STRETCH only
        f32 position = 0.0f;                    // POINT only
        f32 insetStart = 0.0f;                  // STRETCH only
        f32 insetEnd = 0.0f;                    // STRETCH only
        f32 sizeValue = 0.0f;                   // FIXED only
        f32 weight = 1.0f;                      // FILL only; PROGRAM_MIN_WEIGHT to PROGRAM_MAX_WEIGHT
        f32 sizeMin = 0.0f;
        f32 sizeMax = std::numeric_limits<f32>::max();

        [[nodiscard]] bool operator==(const axis_placement &) const = default;
    };

    /// <summary>
    /// How a node arranges its children (11.2). NONE: by their anchors, in its content rectangle (a panel, a button).
    /// </summary>
    enum class container_kind : u8 {
        NONE,
        STACK,
        GRID,
        WRAP,
        OVERLAY,
        SCROLL_VIEW,
        SAFE_AREA,
        SPLIT
    };

    enum class container_axis : u8 {
        ROW,
        COLUMN
    };

    enum class container_justify : u8 {
        START,
        CENTRE,
        END,
        SPACE_BETWEEN
    };

    /// <summary>
    /// A container's parameters; each kind uses the ones named for it. Lengths are reference units.
    /// </summary>
    struct container_layout {
        container_kind kind = container_kind::NONE;
        container_axis axis = container_axis::ROW;                  // stack, scroll view, split
        child_align alignItems = child_align::STRETCH;              // stack; the others arrange with this value
        container_justify justify = container_justify::START;       // stack
        f32 gap = 0.0f;                         // stack and wrap: between children; grid: its "spacing"
        u32 columns = 0;                        // grid: the number of columns; 0 with 'cellSize'
        std::array<f32, 2> cellSize = {};       // grid: a cell's width and height; 0 with 'columns'
        f32 ratio = 0.5f;                       // split: the first pane's share, 0..1
        f32 minFirst = 0.0f;                    // split
        f32 minSecond = 0.0f;                   // split
        f32 divider = 8.0f;                     // split: the thickness of the strip between the panes

        [[nodiscard]] bool operator==(const container_layout &) const = default;
    };

    /// <summary>
    /// True for a container that places its children itself; their anchors then mean nothing. A safe area only insets
    /// its content rectangle, so its children keep theirs.
    /// </summary>
    [[nodiscard]] constexpr bool arranges_children(container_kind kind) noexcept {
        return kind != container_kind::NONE && kind != container_kind::SAFE_AREA;
    }

    /// <summary>
    /// Whether the container lays its children out one after another along an axis, where nothing aligns a single one:
    /// a stack, a wrap (always along x) and a scroll view. running_axis is that axis.
    /// </summary>
    [[nodiscard]] constexpr bool runs_along_an_axis(container_kind kind) noexcept {
        return kind == container_kind::STACK || kind == container_kind::WRAP || kind == container_kind::SCROLL_VIEW;
    }

    [[nodiscard]] constexpr container_axis running_axis(const container_layout &container) noexcept {
        return container.kind == container_kind::WRAP ? container_axis::ROW : container.axis;
    }

    /// <summary>
    /// The render transform (11.1), applied about the pivot: scale, then skew, then rotation, then translation. It
    /// changes paint and hit testing, never layout. A skew of [x, y] leans the upright edges by x degrees, what is
    /// below the pivot to the right, and the level edges by y, what is right of the pivot downwards.
    /// </summary>
    struct render_transform {
        std::array<f32, 2> translate = {};                  // reference units
        std::array<f32, 2> scale = {1.0f, 1.0f};
        std::array<f32, 2> skew = {};                       // degrees, each from -80 to 80
        f32 rotate = 0.0f;                                  // degrees, clockwise on screen

        [[nodiscard]] bool operator==(const render_transform &) const = default;
    };

    /// <summary>
    /// What becomes of a label's text that is larger than its rectangle (12.2): cut at the edge, ended with an
    /// ellipsis, or drawn smaller, down to 'minScale'.
    /// </summary>
    enum class text_overflow : u8 {
        CLIP,
        ELLIPSIS,
        SHRINK
    };

    // Increasing precedence. Missing properties fall through independently (19 15.2).
    enum class control_state : u8 {
        NORMAL, HOVERED, FOCUSED, SELECTED, PRESSED, DISABLED, COUNT
    };

    struct program_look {
        control_state state = control_state::NORMAL;
        std::optional<f32> opacity = {};
        std::optional<std::array<f32, 4>> fill = {};
        std::optional<std::array<f32, 4>> outline = {};

        [[nodiscard]] bool operator==(const program_look &) const = default;
    };

    /// <summary>
    /// Horizontal control. A zero step is continuous. A key step is always positive. Sizes are in reference units.
    /// </summary>
    struct slider_spec {
        f32 minimum = 0.0f;
        f32 maximum = 1.0f;
        f32 step = 0.0f;
        f32 keyStep = 0.05f;
        f32 value = 0.0f;
        std::optional<f32> knobWidth = {};
        std::optional<f32> trackHeight = {};
        std::optional<std::array<f32, 4>> trackColour = {}; // unfilled track, linear RGBA

        [[nodiscard]] f32 clamp(f32 level) const noexcept {
            return std::isnan(level) ? minimum : std::clamp(level, minimum, maximum);
        }

        [[nodiscard]] bool operator==(const slider_spec &) const = default;
    };

    /// <summary>
    /// One node: its place in the tree, placement and the properties its type has (the others keep their defaults). A
    /// container's type is PANEL, one with no colour, so it paints and takes the pointer as a clear panel does.
    /// </summary>
    struct program_node {
        u32 id = 0;
        std::string name = {};
        node_type type = node_type::PANEL;
        u16 parent = PROGRAM_NONE;
        u16 firstChild = PROGRAM_NONE;
        u16 nextSibling = PROGRAM_NONE;
        axis_placement x = {};
        axis_placement y = {};
        std::array<f32, 2> pivot = {0.5f, 0.5f};
        container_layout container = {};
        std::array<f32, 4> padding = {};        // left, top, right, bottom; reference units
        std::array<f32, 4> margin = {};         // left, top, right, bottom; in a stack, grid, wrap or overlay
        render_transform transform = {};
        f32 opacity = 1.0f;                     // 0..1; multiplies into the subtree
        bool clip = false;                      // the subtree is clipped to the node's rectangle
        bool fullBleed = false;                 // placed in the surface: ask bleeds(), not this
        bool visible = true;
        bool enabled = true;
        bool focusable = true;                  // whether a control takes focus
        bool focusScope = false;
        bool trapFocus = false;
        bool lastFocus = false;
        bool wrapFocus = false;
        u32 focusDefault = 0;                   // node id, zero for first eligible
        std::array<u32, 4> nav = {};            // up, down, left, right. Zero is automatic, ~0u stops
        std::array<f32, 4> colour = {};         // panel and button fill, image tint, label text; linear RGBA
        std::optional<slider_spec> slider = {}; // a focusable control, with a track instead of button contents
        std::vector<program_look> looks = {};   // only the states with authored properties
        std::string text = {};                  // label
        f32 size = 0.0f;                        // label: the text size in reference units
        text_overflow overflow = text_overflow::CLIP;       // label
        bool wrap = false;                      // label: lines break at the width of its rectangle
        u16 maxLines = 0;                       // label: 0 for any number
        f32 minScale = 0.75f;                   // label: above 0, up to 1; the least SHRINK draws at
        program_value image = {};               // image: ASSET
        std::array<u16, 4> slice = {};          // image: 9-slice insets in image pixels, left, top, right, bottom
        program_value font = {};                // label: ASSET, the font family; null for the default

        [[nodiscard]] bool supports_state(control_state state) const noexcept {
            return type == node_type::BUTTON || (state != control_state::FOCUSED &&
              state != control_state::HOVERED && state != control_state::PRESSED);
        }

        [[nodiscard]] bool supports_fill() const noexcept {
            return type == node_type::BUTTON || (type == node_type::PANEL && container.kind == container_kind::NONE);
        }

        [[nodiscard]] bool operator==(const program_node &) const = default;
    };

    /// <summary>
    /// Whether the surface places a node (11.3), past the root's aspect frame and the safe area: a "fullBleed" one. In
    /// a container that arranges its children it has no effect, for layout, paint and measuring alike.
    /// </summary>
    [[nodiscard]] inline bool bleeds(std::span<const program_node> nodes, const program_node &node) noexcept {
        return node.fullBleed &&
          (node.parent == PROGRAM_NONE || !arranges_children(nodes[node.parent].container.kind));
    }

    /// <summary>
    /// A node property a binding writes (10.1).
    /// </summary>
    enum class node_property : u8 {
        VISIBLE,            // BOOL, every type
        ENABLED,            // BOOL, button
        COLOUR,             // COLOUR, every type
        LABEL_TEXT,         // STRING, label
        IMAGE,              // ASSET, image
        ANCHOR_END_X,       // FLOAT, a STRETCH x axis: layout.x.anchor.end, clamped to the start and 1
        ANCHOR_END_Y,       // FLOAT, a STRETCH y axis
        ANCHOR_X,           // FLOAT, a POINT x axis: layout.x.anchor, clamped to 0 and 1
        ANCHOR_Y,           // FLOAT, a POINT y axis
        ANCHOR_START_X,     // FLOAT, a STRETCH x axis: layout.x.anchor.start, clamped to 0 and 1
        ANCHOR_START_Y,     // FLOAT, a STRETCH y axis
        OPACITY,            // FLOAT, every type, clamped to 0 and 1
        FONT,               // ASSET, label
        SPLIT_RATIO,        // FLOAT, a split, clamped to 0 and 1
        VALUE               // FLOAT, slider
    };

    /// <summary>
    /// The number of node_property's values.
    /// </summary>
    inline constexpr u8 NODE_PROPERTY_COUNT = 15;

    /// <summary>
    /// One piece of a compiled `fmt` pattern: literal text, or the source value ('number': with grouping).
    /// </summary>
    struct format_segment {
        std::string literal = {};
        bool placeholder = false;
        bool number = false;

        [[nodiscard]] bool operator==(const format_segment &) const = default;
    };

    /// <summary>
    /// One converter of a binding's chain (10.2).
    /// </summary>
    struct program_converter {
        enum class op : u8 {
            FMT,        // BOOL, INT, FLOAT or STRING to STRING through 'format'
            RATIO,      // INT or FLOAT to FLOAT: value / (ratioMember's value, or ratioValue), 0..1
            SELECT      // BOOL to whenTrue or whenFalse, ENUM to one of 'cases'
        };

        op operation = op::FMT;
        std::vector<format_segment> format = {};
        u16 ratioMember = PROGRAM_NONE;
        f32 ratioValue = 1.0f;
        program_value whenTrue = {};
        program_value whenFalse = {};
        std::vector<program_value> cases = {};  // a value for each of the enum's, in the order of its declaration

        [[nodiscard]] bool operator==(const program_converter &) const = default;
    };

    /// <summary>
    /// A ONE_WAY binding: the node property it writes from a contract property through its converters.
    /// </summary>
    struct program_binding {
        u16 node = PROGRAM_NONE;
        node_property property = node_property::VISIBLE;
        u16 source = PROGRAM_NONE;              // a property's member index
        std::vector<program_converter> converters = {};
        bool twoWay = false;

        [[nodiscard]] bool operator==(const program_binding &) const = default;
    };

    /// <summary>
    /// A declared event or presentation change requested by a route (9.2).
    /// </summary>
    struct program_action {
        enum class op : u8 {
            EMIT, SHOW, PUSH, HIDE, POP, BACK, SELECT, CLEAR_SELECTION, COUNT
        };

        op operation = op::EMIT;
        u16 event = PROGRAM_NONE;               // the event's member index
        std::string target = {};                // registry name for show, push and hide
        u16 node = PROGRAM_NONE;                // the node that gains or loses selection

        [[nodiscard]] bool operator==(const program_action &) const = default;
    };

    enum class route_trigger : u8 {
        CLICK, EDIT, CHANGE, COUNT
    };

    /// <summary>
    /// What a button activation or a slider event runs (7.3, 14.3).
    /// </summary>
    struct program_route {
        u16 node = PROGRAM_NONE;                // PROGRAM_NONE names the MENU action
        std::vector<program_action> actions = {};
        route_trigger trigger = route_trigger::CLICK;

        [[nodiscard]] bool operator==(const program_route &) const = default;
    };

    /// <summary>
    /// Where a text-drawing node's font family comes from (12.8): none of its own (the default family), one it names,
    /// or a binding, whose value may name none.
    /// </summary>
    enum class program_family_source : u8 {
        NONE,
        LITERAL,
        BOUND
    };

    /// <summary>
    /// One text-drawing node, for the font-use analysis; a BOUND one's 'family' is the one it names beside the binding.
    /// </summary>
    struct program_text_node {
        u32 nodeId = 0;
        program_family_source source = program_family_source::NONE;
        core::uuid family = {};

        [[nodiscard]] bool operator==(const program_text_node &) const = default;
    };

    /// <summary>
    /// A contract this document's extends (18.9), and how many members of each sort it has: the properties, the exposed
    /// elements' members and the events of a base come first among the document's own of that sort.
    /// </summary>
    struct program_ancestor {
        std::string name = {};
        u64 hash = 0;
        u64 publicHash = 0;
        u16 properties = 0;
        u16 elementMembers = 0;
        u16 events = 0;

        [[nodiscard]] bool operator==(const program_ancestor &) const = default;
    };

    /// <summary>
    /// The most ancestors a document has.
    /// </summary>
    inline constexpr usize PROGRAM_MAX_ANCESTORS = 3;

    /// <summary>
    /// A compiled UI document. A derived one is whole: it holds what it inherits, and its ids are qualified, the level
    /// they are from above their 24 bits.
    /// </summary>
    struct ui_program {
        program_contract contract = {};
        u64 publicHash = 0;                     // of the members a document that nests this one may name (7.7)
        std::vector<program_ancestor> ancestors = {};       // the nearest first
        bool modal = false;
        bool blocksInput = false;
        bool closeOnBack = false;
        bool backendExit = false;
        u16 backEvent = PROGRAM_NONE;
        bool capture = false;
        u32 defaultFocus = 0;
        bool widget = false;                    // "kind": "WIDGET", which other documents nest or extend
        f32 aspectMin = 0.0f;                   // the root's aspect frame, width over height (11.3); 0: no bound
        f32 aspectMax = 0.0f;
        std::vector<program_node> nodes = {};
        std::vector<program_binding> bindings = {};
        std::vector<u32> bindingStart = {};     // per property member index, then one end: a CSR range into
        std::vector<u16> bindingsBySource = {}; // the bindings that read the property (the reverse index of 10.10)
        std::vector<program_route> routes = {};
        std::vector<program_text_node> textNodes = {};
        std::vector<core::uuid> dependencies = {};  // sorted, unique

        [[nodiscard]] bool operator==(const ui_program &) const = default;

        /// <summary>
        /// The bindings that read a property (by member index), as their source or as a `ratio` maximum: each
        /// once, in binding order; empty for any other index.
        /// </summary>
        [[nodiscard]] std::span<const u16> bindings_of(u16 member) const noexcept;
    };

    /// <summary>
    /// True when a node has that member: an element is exposed with no other.
    /// </summary>
    [[nodiscard]] bool has_element_member(const program_node &node, element_member member) noexcept;

    /// <summary>
    /// The hash of 7.5 (see contract.cpp for the bytes hashed).
    /// </summary>
    [[nodiscard]] u64 compute_contract_hash(const ui_program &program);

    /// <summary>
    /// What tells a property's type from another of its kind: the hash of its enum, or of the record of a RECORD or of
    /// a LIST's rows, as the contract's hash holds it (contract.cpp); the asset type an ASSET names; 0 for the rest.
    /// </summary>
    [[nodiscard]] u64 property_type_hash(const program_contract &contract, const program_property &property) noexcept;

    /// <summary>
    /// Whether a value of 'kind', whose enum or record is 'type', keeps the reader's rules: the kind, an ENUM's place
    /// in its enum, a RECORD's fields one by one, a LIST's rows, a text's key and arguments, a DATETIME's years and a
    /// DURATION's length.
    /// </summary>
    [[nodiscard]] bool value_valid(
      const program_contract &contract,
      program_kind kind,
      u16 type,
      const program_value &value
    ) noexcept;

    /// <summary>
    /// Whether a binding keeps the rules the compiler enforces: its property suits its node, the converter chain's
    /// kinds line up from the source to the property, a `ratio` maximum is an INT or FLOAT property or a number
    /// above 0, and `select` comes last. Its indices are checked too.
    /// </summary>
    [[nodiscard]] bool binding_valid(const ui_program &program, const program_binding &binding) noexcept;

    /// <summary>
    /// Builds 'program''s reverse index from its bindings: each binding under every property it reads.
    /// </summary>
    void build_reverse_index(ui_program &program);

    /// <summary>
    /// The cooked payload of a program.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> encode_program(const ui_program &program);

    /// <summary>
    /// Reads a cooked payload; fails with DOCUMENT_INVALID on a payload this build did not write, that breaks an
    /// index rule, or whose bindings break a rule the compiler enforces (binding_valid).
    /// </summary>
    [[nodiscard]] core::result<ui_program> decode_program(std::span<const std::byte> payload);
}
