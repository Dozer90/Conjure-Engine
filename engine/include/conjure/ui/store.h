#pragma once

#include "conjure/ui/handles.h"
#include "conjure/ui/value.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

// The presentation store (docs/design/19_ui_system.md 5): every member of one instance, with the value the frontend
// sees (published), the value a writer staged this frame (pending) and the value published before the last change
// (previous). Backend, step-1, editor and protocol writes are staged and published together at step 3; step-4
// frontend writes go straight to the published value. Sized once from the contract and never resized; a STRING
// member rotates three capacity-keeping buffers, so publishing copies nothing and a steady frame allocates nothing.
//
//   ui::presentation_store store(layout);                          // one member_layout per member
//   CONJURE_CHECK_OK(store.stage(SCORE, ui::value_view::of_int(10), ui::change_origin::BACKEND, {}));
//   CHECK(store.read_backend(SCORE).as_int() == 10);                // read-your-writes
//   CHECK(store.read_published(SCORE).as_int() == 0);               // the frontend still sees the default
//   store.publish(frameIndex, handle, sink);                        // step 3: sink.on_published(...) per change

namespace conjure::ui {

    /// <summary>
    /// The state bits of one member (19 5.1).
    /// </summary>
    enum class member_flags : u8 {
        NONE = 0,
        PENDING = 1 << 0,       // a staged value waits for step 3
        CHANGED = 1 << 1,       // the published value changed in the frame that set it; read it only in that frame
        CONFLICT = 1 << 2       // a staged step-1 edit was replaced by another writer's value this frame (5.2)
    };
    CONJURE_ENUM_FLAGS(member_flags);

    /// <summary>
    /// What the store needs of one member, in member-index order: its kind, its direction, the bytes a STRING
    /// reserves and its default. A STRING default views bytes the caller owns only until the store is built.
    /// </summary>
    struct member_layout {
        value_view defaultValue = {};                       // its kind is the member's kind
        u32 capacity = DEFAULT_STRING_CAPACITY;             // STRING: bytes reserved per buffer (maxBytes)
        member_direction direction = member_direction::SHARED;
    };

    /// <summary>
    /// One member whose published value changed at a publication (19 5.4, 10.10): the instance, the member, the
    /// origin, cause and writer of the value that won. The previous and current values are read from the store.
    /// </summary>
    struct published_change {
        instance_handle instance = {};
        member_index member = NO_MEMBER;
        change_origin origin = change_origin::DEFAULT;
        change_cause cause = {};
        u32 writerTag = 0;                      // the winning writer's script slot or reaction id; 0: none
    };

    /// <summary>
    /// A step-1 user edit another writer replaced in the same frame (19 5.2: the entry naming both writers), seen at
    /// the publication that settles it, whether or not the final value changed the published one.
    /// </summary>
    struct write_conflict {
        instance_handle instance = {};
        member_index member = NO_MEMBER;
        change_origin winnerOrigin = change_origin::DEFAULT;    // the origin of the value staged last
        change_cause winnerCause = {};
        u32 winnerTag = 0;
        change_cause userCause = {};                            // the replaced USER edit's cause (its control)
        u32 userTag = 0;
        bool published = false;                                 // the final value changed the published one
    };

    /// <summary>
    /// Receives what a publication settles, in member-index order within an instance (step 4.2 marks the dependents;
    /// the event queue raises a Changed occurrence for a member with a live subscription; the inspector's value
    /// history records conflicts). For one member, on_conflict comes before on_published. A sink records what it is
    /// told and acts after the publication: it must not stage, create, destroy, register or publish on the context
    /// being published, nor stage into or publish the store (the context and the store assert on each).
    /// </summary>
    class CONJURE_API change_sink {
        public:
            change_sink();
            virtual ~change_sink();

            change_sink(const change_sink &) = delete;
            change_sink &operator=(const change_sink &) = delete;

        public:
            /// <summary>
            /// One published change. Called inside publish(): must not stage, create, destroy, register or publish
            /// on the context being published.
            /// </summary>
            virtual void on_published(const published_change &change) = 0;

            /// <summary>
            /// One settled conflict; does nothing unless overridden. Called inside publish(): must not stage,
            /// create, destroy, register or publish on the context being published.
            /// </summary>
            virtual void on_conflict(const write_conflict &conflict);
    };

    /// <summary>
    /// The members of one instance and their staged and published values (19 5.1-5.4). Single-threaded: the owning
    /// context checks the calling thread before it reaches the store.
    /// </summary>
    class CONJURE_API presentation_store {
        private:
            /// <summary>
            /// 24 bytes holding an inline value, native byte order; a STRING member's cells are unused (its bytes
            /// live in its string buffers).
            /// </summary>
            struct value_cell {
                alignas(8) std::array<std::byte, 24> bytes = {};
            };

            struct member_slot {
                value_cell published = {};
                value_cell pending = {};                    // meaningful while PENDING is set
                value_cell previous = {};                   // the value published before the last change
                u64 lastChangeFrame = 0;
                change_cause lastCause = {};                // the cause of the published value
                change_cause pendingCause = {};             // the cause of the staged value, while PENDING
                change_cause conflictCause = {};            // the replaced USER edit's cause, while CONFLICT
                u32 writerTag = 0;                          // the published value's writer: script slot or reaction id
                u32 pendingWriterTag = 0;                   // the staged value's writer, while PENDING
                u32 conflictWriterTag = 0;                  // the replaced USER edit's writer, while CONFLICT
                u32 text = 0;                               // STRING: index into mTexts
                change_origin lastOrigin = change_origin::DEFAULT;
                change_origin pendingOrigin = change_origin::DEFAULT;
                member_flags flags = member_flags::NONE;
                value_kind kind = value_kind::BOOL;
                member_direction direction = member_direction::SHARED;
            };

            /// <summary>
            /// The three buffers of a STRING member; publication rotates which one is pending, published and
            /// previous, so it copies nothing.
            /// </summary>
            struct text_buffers {
                std::array<std::string, 3> buffers = {};
                u8 published = 0;
                u8 pending = 1;
                u8 previous = 2;
            };

            std::vector<member_slot> mSlots = {};           // sized at construction, never resized
            std::vector<text_buffers> mTexts = {};
            std::vector<member_index> mPendingMembers = {};  // members with PENDING set; capacity kept
            std::vector<member_index> mChangedMembers = {};  // members with CHANGED set; capacity kept
            bool mPublishing = false;                       // inside publish(): the sink may not stage or publish

        public:
            /// <summary>
            /// A store of one member per layout entry, each published at its default with origin DEFAULT. A member
            /// of a kind the store does not hold (is_stored_kind false) asserts and holds a BOOL; contracts refuse
            /// those kinds before a store is built. A STRING default longer than MAX_STRING_BYTES is cut at it.
            /// </summary>
            explicit presentation_store(std::span<const member_layout> members);
            ~presentation_store();

            presentation_store(const presentation_store &) = delete;
            presentation_store &operator=(const presentation_store &) = delete;
            presentation_store(presentation_store &&) noexcept = default;
            presentation_store &operator=(presentation_store &&) noexcept = default;

        public:
            /// <summary>
            /// Stages a value for the next publication (19 5.2): BACKEND, USER, EDITOR, AGENT, PREVIEW,
            /// APPLY_STATE, RELOAD and RESET writes. A later stage of the same member replaces the earlier one.
            /// Fails with UNKNOWN_MEMBER, KIND_MISMATCH, READ_ONLY (a BACKEND write to an OUTPUT member, a USER
            /// write to an INPUT one), INVALID_ARGUMENT (a STRING over MAX_STRING_BYTES, naming the member; or a
            /// FRONTEND or DEFAULT origin, which never stages), INVALID_STATE (asserting: a sink staging inside
            /// publish) and writes nothing then. A STRING view the store returned for this member's staged value is
            /// invalid after the next stage of it.
            /// </summary>
            [[nodiscard]] core::result<void> stage(
              member_index member,
              const value_view &value,
              change_origin origin,
              const change_cause &cause,
              u32 writerTag = 0
            );

            /// <summary>
            /// Writes a step-4 value straight to the published value with origin FRONTEND (19 5.2): the previous
            /// value is kept, CHANGED set and the cause, writer and 'frameIndex' (the frame being run) recorded when
            /// it differs. A value staged for the member still publishes at the next step 3 if it differs from this
            /// one. Fails with UNKNOWN_MEMBER, KIND_MISMATCH, READ_ONLY (an INPUT member) and INVALID_ARGUMENT (a
            /// STRING over MAX_STRING_BYTES).
            /// </summary>
            [[nodiscard]] core::result<void> write_frontend(
              u64 frameIndex,
              member_index member,
              const value_view &value,
              const change_cause &cause,
              u32 writerTag = 0
            );

            /// <summary>
            /// Step 3 (19 5.1, 5.4): each staged member whose final staged value differs from its published value
            /// under values_equal becomes published (the old one previous) with the staged value's origin, cause and
            /// writer, and 'changes' receives it; an equal one publishes nothing and keeps the published value's
            /// origin, cause and writer. A member with CONFLICT set reaches 'changes' as a write_conflict either way.
            /// Clears every PENDING and CONFLICT, and the CHANGED marks left since the store's previous publication,
            /// which may be several frames old: a store is published only in a frame something was staged into it,
            /// so a reader of changes uses 'changes', not CHANGED from an earlier frame. Visits the staged members
            /// only. Returns the number of changes. Called again from inside 'changes', it asserts and returns 0.
            /// </summary>
            u32 publish(u64 frameIndex, instance_handle owner, change_sink &changes);

            /// <summary>
            /// The value Game code reads (19 5.2, read-your-writes): the staged value while one waits, else the
            /// published value. An unknown member asserts and gives BOOL false.
            /// </summary>
            [[nodiscard]] value_view read_backend(member_index member) const noexcept;

            /// <summary>
            /// The value the frontend sees. An unknown member asserts and gives BOOL false.
            /// </summary>
            [[nodiscard]] value_view read_published(member_index member) const noexcept;

            /// <summary>
            /// The value published before the member's last change (its default before any). An unknown member
            /// asserts and gives BOOL false.
            /// </summary>
            [[nodiscard]] value_view read_previous(member_index member) const noexcept;

            /// <summary>
            /// The member's state bits; NONE for an unknown member.
            /// </summary>
            [[nodiscard]] member_flags flags(member_index member) const noexcept;

            /// <summary>
            /// The origin of the published value (DEFAULT before any change).
            /// </summary>
            [[nodiscard]] change_origin last_origin(member_index member) const noexcept;

            /// <summary>
            /// The cause of the staged value while one waits, else of the published value.
            /// </summary>
            [[nodiscard]] change_cause last_cause(member_index member) const noexcept;

            /// <summary>
            /// The writer of the staged value while one waits, else of the published value (0: none).
            /// </summary>
            [[nodiscard]] u32 last_writer(member_index member) const noexcept;

            /// <summary>
            /// The frame of the member's last change, published or written by the frontend (0 before any).
            /// </summary>
            [[nodiscard]] u64 last_change_frame(member_index member) const noexcept;

            /// <summary>
            /// The member's kind; BOOL for an unknown member.
            /// </summary>
            [[nodiscard]] value_kind kind_of(member_index member) const noexcept;

            /// <summary>
            /// The member's direction; SHARED for an unknown member.
            /// </summary>
            [[nodiscard]] member_direction direction_of(member_index member) const noexcept;

            /// <summary>
            /// The number of members.
            /// </summary>
            [[nodiscard]] usize member_count() const noexcept {
                return mSlots.size();
            }

            /// <summary>
            /// True while any member holds a staged value.
            /// </summary>
            [[nodiscard]] bool has_pending() const noexcept {
                return !mPendingMembers.empty();
            }

        private:
            [[nodiscard]] core::result<void> check_write(
              member_index member,
              const value_view &value,
              bool frontend
            ) const;
            void store_value(member_slot &slot, value_cell &cell, u8 textBuffer, const value_view &value);
            [[nodiscard]] value_view view_of(const member_slot &slot, const value_cell &cell, u8 textBuffer) const;
    };
}
