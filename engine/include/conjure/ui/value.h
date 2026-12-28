#pragma once

#include "conjure/ui/handles.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <string_view>
#include <type_traits>

// The values a UI document's members hold and the record of how each change came about (docs/design/19_ui_system.md
// 5.1, 5.4, 5.5, 7.2, 7.3). A value_view is a typed, non-owning view of one value: inline kinds are copied into it; a
// STRING, a LOCALISED_TEXT, a RECORD and a LIST view bytes someone else owns (the store's buffers, the caller's) for as
// long as they live. value_data.h writes and reads the bytes of the last three.
//
//   const ui::value_view score = ui::value_view::of_int(120);
//   const ui::value_view name = ui::value_view::of_string("Ada");          // views the literal
//   CHECK(ui::values_equal(ui::value_view::of_float(-0.0f), ui::value_view::of_float(0.0f)));

namespace conjure::ui {

    /// <summary>
    /// The kind of a member (19 7.2). The values are stable: the contract hash, the C# facades and the native API
    /// name kinds by them.
    /// </summary>
    enum class value_kind : u8 {
        BOOL,
        INT,                // i32
        FLOAT,              // f32
        ENUM,               // u32, the value's place among the names declared in the contract
        COLOUR,             // linear RGBA, 4 x f32
        STRING,             // UTF-8 bytes, at most MAX_STRING_BYTES
        LOCALISED_TEXT,     // a string-table key and up to four arguments
        ASSET,              // an asset id: image, UI document, audio clip or font
        ID,                 // an opaque u64
        DATETIME,           // i64 milliseconds since 1970-01-01T00:00:00Z
        ANCHOR,             // an entity and an offset
        RECORD,
        LIST,
        DURATION            // i64 milliseconds, signed; appended, so the values above stay what they were
    };

    /// <summary>
    /// The stable upper-case name of a kind ("STRING"), as documents spell it; "" for unknown values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view value_kind_name(value_kind kind) noexcept;

    /// <summary>
    /// True for the kinds whose views name bytes someone else owns: STRING, LOCALISED_TEXT, RECORD, LIST.
    /// </summary>
    [[nodiscard]] constexpr bool views_bytes(value_kind kind) noexcept {
        return kind == value_kind::STRING || kind == value_kind::LOCALISED_TEXT || kind == value_kind::RECORD ||
          kind == value_kind::LIST;
    }

    /// <summary>
    /// The bytes a value of an inline kind takes, from 1 (BOOL) to 20 (ANCHOR); 0 for a kind that views bytes.
    /// </summary>
    [[nodiscard]] CONJURE_API usize inline_size(value_kind kind) noexcept;

    /// <summary>
    /// The storage of an inline value, native byte order; what the kind does not use is 0.
    /// </summary>
    using inline_value = std::array<std::byte, 24>;

    /// <summary>
    /// An ANCHOR value (19 13.6): an entity of the game and an offset from it in world units.
    /// </summary>
    struct anchor_value {
        u64 entity = 0;
        math::vec3 offset = math::vec3(0.0f);
    };

    /// <summary>
    /// Who may write a member (19 5.3). SHARED: backend and frontend; INPUT: the backend, the frontend reads;
    /// OUTPUT: the frontend, a backend write fails with READ_ONLY. INPUT and OUTPUT avoid the Windows macros IN
    /// and OUT.
    /// </summary>
    enum class member_direction : u8 {
        SHARED,
        INPUT,
        OUTPUT
    };

    /// <summary>
    /// Which writer staged or wrote a value, which decides when it publishes (19 5.2, 5.5).
    /// </summary>
    enum class change_origin : u8 {
        DEFAULT,        // the document's default, before any write
        BACKEND,        // Game code (C#), staged
        USER,           // a player's input in step 1, staged
        FRONTEND,       // a step-4 reaction, action or binding, written to the published value
        EDITOR,         // the inspector, staged
        AGENT,          // the protocol, staged
        PREVIEW,        // a preview sample set, staged
        APPLY_STATE,    // the protocol's apply_state, staged
        RELOAD,         // a document reload
        RESET           // a profile reset to the document default
    };

    /// <summary>
    /// How a change or an event came about (19 7.3): what events report to their handlers.
    /// </summary>
    enum class change_method : u8 {
        DIRECT,     // a player's input through the routing seam; input.inject, ui.invoke and replay included
        SCRIPT,     // Game C#: a write to an exposed member or element, or a call
        INDIRECT,   // the UI itself, because of a change elsewhere; timers, transition ends, lifecycle hooks
        TOOL,       // the editor and the protocol: inspector, sample sets, apply_state, ui.set_property, reload
        RESET       // a profile reset returning a member to its document default
    };

    /// <summary>
    /// The method a write of this origin starts with (19 5.5): BACKEND gives SCRIPT, USER gives DIRECT, EDITOR,
    /// PREVIEW, APPLY_STATE and RELOAD give TOOL, RESET gives RESET. AGENT gives TOOL (the protocol's input
    /// commands enter as USER); FRONTEND and DEFAULT give INDIRECT, a FRONTEND writer passing on the cause of the
    /// change that triggered it instead.
    /// </summary>
    [[nodiscard]] constexpr change_method method_of(change_origin origin) noexcept {
        switch (origin) {
            case change_origin::BACKEND:
                return change_method::SCRIPT;
            case change_origin::USER:
                return change_method::DIRECT;
            case change_origin::EDITOR:
            case change_origin::AGENT:
            case change_origin::PREVIEW:
            case change_origin::APPLY_STATE:
            case change_origin::RELOAD:
                return change_method::TOOL;
            case change_origin::RESET:
                return change_method::RESET;
            case change_origin::DEFAULT:
            case change_origin::FRONTEND:
                return change_method::INDIRECT;
        }
        return change_method::INDIRECT;
    }

    /// <summary>
    /// Flags of a change's cause (19 5.1).
    /// </summary>
    enum class change_cause_flags : u8 {
        NONE = 0,
        FROM_HOST_BIND = 1 << 0     // written down by a host's TWO_WAY bind; never written back up (18.4)
    };
    CONJURE_ENUM_FLAGS(change_cause_flags);

    /// <summary>
    /// What started a change, and where (19 5.1, 7.3). A caller with no place passes the default: INDIRECT, no
    /// instance, no node. 8 bytes.
    /// </summary>
    struct change_cause {
        u32 placeInstance = INVALID_INSTANCE_SLOT;      // the instance slot the cause landed on
        u16 placeNode = NO_NODE;                        // NO_NODE when the place is the instance itself
        change_method method = change_method::INDIRECT;
        change_cause_flags flags = change_cause_flags::NONE;

        [[nodiscard]] constexpr bool operator==(const change_cause &) const noexcept = default;
    };

    static_assert(sizeof(change_cause) == 8, "change_cause is 8 bytes (19 5.1)");

    /// <summary>
    /// The hard ceiling of a STRING value in every configuration (19 5.1): a longer write fails with
    /// INVALID_ARGUMENT naming the member.
    /// </summary>
    inline constexpr u32 MAX_STRING_BYTES = 64u * 1024u;

    /// <summary>
    /// The byte capacity a STRING member reserves when its contract names no maxBytes (19 5.1).
    /// </summary>
    inline constexpr u32 DEFAULT_STRING_CAPACITY = 256;

    /// <summary>
    /// One value of one kind. Inline kinds are copied into the view; the others view their bytes, which must outlive
    /// the view (a view the store returns lives until the member's next publication or write). A default view is
    /// BOOL false. Reading a view as another kind asserts and returns that kind's zero value.
    /// </summary>
    class CONJURE_API value_view {
        private:
            std::string_view mText = {};                // the kinds that view bytes
            inline_value mBytes = {};                   // the others
            value_kind mKind = value_kind::BOOL;

        public:
            constexpr value_view() noexcept = default;

        public:
            /// <summary>
            /// A BOOL value.
            /// </summary>
            [[nodiscard]] static value_view of_bool(bool value) noexcept;

            /// <summary>
            /// An INT value.
            /// </summary>
            [[nodiscard]] static value_view of_int(i32 value) noexcept;

            /// <summary>
            /// A FLOAT value, kept bit for bit (NaN payloads and -0 included; equality canonicalises them).
            /// </summary>
            [[nodiscard]] static value_view of_float(f32 value) noexcept;

            /// <summary>
            /// A COLOUR value: linear r, g, b, a.
            /// </summary>
            [[nodiscard]] static value_view of_colour(math::vec4 value) noexcept;

            /// <summary>
            /// A STRING value viewing 'utf8', which must outlive the view.
            /// </summary>
            [[nodiscard]] static value_view of_string(std::string_view utf8) noexcept;

            /// <summary>
            /// An ASSET value; the null id is "no asset".
            /// </summary>
            [[nodiscard]] static value_view of_asset(assets::asset_id value) noexcept;

            /// <summary>
            /// An ENUM value: its place among the names of its enum.
            /// </summary>
            [[nodiscard]] static value_view of_enum(u32 place) noexcept;

            /// <summary>
            /// An ID value.
            /// </summary>
            [[nodiscard]] static value_view of_id(u64 value) noexcept;

            /// <summary>
            /// A DATETIME value: milliseconds since 1970-01-01T00:00:00Z.
            /// </summary>
            [[nodiscard]] static value_view of_datetime(i64 milliseconds) noexcept;

            /// <summary>
            /// A DURATION value: milliseconds, negative for a time the other way.
            /// </summary>
            [[nodiscard]] static value_view of_duration(i64 milliseconds) noexcept;

            /// <summary>
            /// An ANCHOR value.
            /// </summary>
            [[nodiscard]] static value_view of_anchor(const anchor_value &value) noexcept;

            /// <summary>
            /// A LOCALISED_TEXT, RECORD or LIST value viewing 'encoded' (value_data.h), which must outlive the view;
            /// a STRING views its text. Another kind asserts and gives its zero value.
            /// </summary>
            [[nodiscard]] static value_view of_bytes(value_kind kind, std::string_view encoded) noexcept;

            /// <summary>
            /// A value of an inline kind from its storage. A kind that views bytes asserts and gives its zero value.
            /// </summary>
            [[nodiscard]] static value_view of_inline(value_kind kind, const inline_value &bytes) noexcept;

            /// <summary>
            /// The kind's zero value: false, 0, 0.0, an enum's first value, transparent black, the empty string or
            /// text, no asset, 1970-01-01T00:00:00Z, no entity, a list with no rows, and a record with no fields.
            /// </summary>
            [[nodiscard]] static value_view zero_of(value_kind kind) noexcept;

        public:
            /// <summary>
            /// The kind of the value.
            /// </summary>
            [[nodiscard]] value_kind kind() const noexcept {
                return mKind;
            }

            /// <summary>
            /// The BOOL value; asserts on another kind and returns false.
            /// </summary>
            [[nodiscard]] bool as_bool() const noexcept;

            /// <summary>
            /// The INT value; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] i32 as_int() const noexcept;

            /// <summary>
            /// The FLOAT value, bit for bit; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] f32 as_float() const noexcept;

            /// <summary>
            /// The COLOUR value; asserts on another kind and returns transparent black.
            /// </summary>
            [[nodiscard]] math::vec4 as_colour() const noexcept;

            /// <summary>
            /// The STRING value's bytes; asserts on another kind and returns the empty string.
            /// </summary>
            [[nodiscard]] std::string_view as_string() const noexcept;

            /// <summary>
            /// The ASSET value; asserts on another kind and returns the null id.
            /// </summary>
            [[nodiscard]] assets::asset_id as_asset() const noexcept;

            /// <summary>
            /// The ENUM value's place among the names of its enum; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] u32 as_enum() const noexcept;

            /// <summary>
            /// The ID value; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] u64 as_id() const noexcept;

            /// <summary>
            /// The DATETIME value's milliseconds since 1970-01-01T00:00:00Z; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] i64 as_datetime() const noexcept;

            /// <summary>
            /// The DURATION value's milliseconds; asserts on another kind and returns 0.
            /// </summary>
            [[nodiscard]] i64 as_duration() const noexcept;

            /// <summary>
            /// The ANCHOR value; asserts on another kind and returns no entity.
            /// </summary>
            [[nodiscard]] anchor_value as_anchor() const noexcept;

            /// <summary>
            /// The bytes a value views: a STRING's text, or what value_data.h reads. Empty for an inline kind.
            /// </summary>
            [[nodiscard]] std::string_view bytes() const noexcept {
                return mText;
            }

            /// <summary>
            /// The storage of an inline kind's value; all 0 for a kind that views bytes.
            /// </summary>
            [[nodiscard]] const inline_value &inline_bytes() const noexcept {
                return mBytes;
            }
    };

    static_assert(std::is_trivially_copyable_v<value_view>, "value_view is passed and kept by value");

    /// <summary>
    /// Equality under the kinds' rules (19 5.4): FLOAT, COLOUR and an ANCHOR's offset canonicalised bitwise (every NaN
    /// is one quiet NaN and -0 is +0 before comparing); STRING by bytes; LOCALISED_TEXT by its key and its arguments in
    /// their order, RECORD field by field and LIST row by row, each under its own kind's rule; the others bitwise.
    /// Values of two kinds are never equal.
    /// </summary>
    [[nodiscard]] CONJURE_API bool values_equal(const value_view &left, const value_view &right) noexcept;
}
