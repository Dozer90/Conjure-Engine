#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <array>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The compiled form of a UI document (docs/design/19_ui_system.md 18.5): what the importer writes as the cooked
// payload and the runtime reads. Model code: only core types here; the folder includes only core, yyjson and core-only
// UI headers (D33). The enumerations that mirror the public ones (program_kind and ui::value_kind, program_direction
// and ui::member_direction) are pinned to them in ui_document.cpp.
//
// Indices, not ids, link the tables: nodes are in pre-order (index 0 is the root), contract properties take member
// indices 0..P-1 in member-id order (their store slots) and events P..P+E-1 in member-id order.

namespace conjure::ui::detail {

    /// <summary>
    /// The version of the cooked program (the UI document type's asset_type_desc::version).
    /// </summary>
    inline constexpr u32 PROGRAM_VERSION = 1;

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
    /// The value kinds this build stores; the values equal ui::value_kind's.
    /// </summary>
    enum class program_kind : u8 {
        BOOL = 0,
        INT = 1,
        FLOAT = 2,
        COLOUR = 4,
        STRING = 5,
        ASSET = 7
    };

    /// <summary>
    /// A contract property's direction; the values equal ui::member_direction's.
    /// </summary>
    enum class program_direction : u8 {
        SHARED,
        INPUT,
        OUTPUT
    };

    /// <summary>
    /// A literal: a default, or a value a converter produces. BOOL and INT use 'integer', FLOAT numbers[0], COLOUR
    /// all four numbers (linear RGBA), STRING 'text'; ASSET 'asset' (null for none) with its path as written in
    /// 'text'.
    /// </summary>
    struct program_value {
        program_kind kind = program_kind::BOOL;
        i32 integer = 0;
        std::array<f32, 4> numbers = {};
        std::string text = {};
        core::uuid asset = {};

        [[nodiscard]] bool operator==(const program_value &) const = default;
    };

    struct program_property {
        u32 id = 0;
        std::string name = {};
        program_kind kind = program_kind::BOOL;
        program_direction direction = program_direction::SHARED;
        u32 maxBytes = 0;                       // STRING: the store's capacity in bytes; 0 for other kinds
        program_value defaultValue = {};

        [[nodiscard]] bool operator==(const program_property &) const = default;
    };

    struct program_event {
        u32 id = 0;
        std::string name = {};

        [[nodiscard]] bool operator==(const program_event &) const = default;
    };

    /// <summary>
    /// The exposed contract: properties then events, each in member-id order, and the hash of 7.5.
    /// </summary>
    struct program_contract {
        std::string name = {};
        std::vector<program_property> properties = {};
        std::vector<program_event> events = {};
        u64 hash = 0;

        [[nodiscard]] bool operator==(const program_contract &) const = default;

        /// <summary>
        /// The member index of a property or event of that name, or PROGRAM_NONE.
        /// </summary>
        [[nodiscard]] u16 find(std::string_view memberName) const noexcept;
    };

    enum class node_type : u8 {
        PANEL,
        IMAGE,
        LABEL,
        BUTTON
    };

    /// <summary>
    /// One axis of a node's placement (11.1, the anchors-only subset). POINT: the pivot sits at 'anchor' (a fraction
    /// of the parent's content rectangle) plus 'position'; the size is FIXED 'sizeValue' or FIT, clamped to
    /// [sizeMin, sizeMax]. STRETCH: the element spans anchor..anchorEnd less the insets, clamped to [sizeMin,
    /// sizeMax] about the pivot. Lengths are reference units.
    /// </summary>
    struct axis_placement {
        enum class mode : u8 {
            POINT,
            STRETCH
        };
        enum class size_mode : u8 {
            FIT,
            FIXED
        };

        mode placement = mode::STRETCH;
        size_mode size = size_mode::FIT;        // POINT only
        f32 anchor = 0.0f;                      // POINT: the anchor; STRETCH: the start
        f32 anchorEnd = 1.0f;                   // STRETCH only
        f32 position = 0.0f;                    // POINT only
        f32 insetStart = 0.0f;                  // STRETCH only
        f32 insetEnd = 0.0f;                    // STRETCH only
        f32 sizeValue = 0.0f;                   // POINT FIXED only
        f32 sizeMin = 0.0f;
        f32 sizeMax = std::numeric_limits<f32>::max();

        [[nodiscard]] bool operator==(const axis_placement &) const = default;
    };

    /// <summary>
    /// One node: its place in the tree, placement and the properties its type has (the others keep their defaults).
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
        bool visible = true;
        bool enabled = true;                    // button
        std::array<f32, 4> colour = {};         // panel and button fill, image tint, label text; linear RGBA
        std::string text = {};                  // label
        f32 size = 0.0f;                        // label: the text size in reference units
        program_value image = {};               // image: ASSET
        program_value font = {};                // label: ASSET, the font family; null for the default

        [[nodiscard]] bool operator==(const program_node &) const = default;
    };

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
        ANCHOR_END_Y        // FLOAT, a STRETCH y axis
    };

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
            SELECT      // BOOL to whenTrue or whenFalse
        };

        op operation = op::FMT;
        std::vector<format_segment> format = {};
        u16 ratioMember = PROGRAM_NONE;
        f32 ratioValue = 1.0f;
        program_value whenTrue = {};
        program_value whenFalse = {};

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

        [[nodiscard]] bool operator==(const program_binding &) const = default;
    };

    /// <summary>
    /// An action a route runs (9.2): this build has `emit` of a declared event.
    /// </summary>
    struct program_action {
        enum class op : u8 {
            EMIT
        };

        op operation = op::EMIT;
        u16 event = PROGRAM_NONE;               // the event's member index

        [[nodiscard]] bool operator==(const program_action &) const = default;
    };

    /// <summary>
    /// A node's route (14.3): what a click on a button runs, queued for the next step 2.
    /// </summary>
    struct program_route {
        u16 node = PROGRAM_NONE;
        std::vector<program_action> actions = {};

        [[nodiscard]] bool operator==(const program_route &) const = default;
    };

    /// <summary>
    /// Where a text-drawing node's font family comes from (12.8): none of its own (the default family), or one it
    /// names.
    /// </summary>
    enum class program_family_source : u8 {
        NONE,
        LITERAL
    };

    /// <summary>
    /// One text-drawing node, for the font-use analysis.
    /// </summary>
    struct program_text_node {
        u32 nodeId = 0;
        program_family_source source = program_family_source::NONE;
        core::uuid family = {};

        [[nodiscard]] bool operator==(const program_text_node &) const = default;
    };

    /// <summary>
    /// A compiled UI document.
    /// </summary>
    struct ui_program {
        program_contract contract = {};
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
    /// The hash of 7.5 (see contract.cpp for the bytes hashed).
    /// </summary>
    [[nodiscard]] u64 compute_contract_hash(const program_contract &contract) noexcept;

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
