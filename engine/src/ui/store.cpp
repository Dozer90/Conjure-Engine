#include "conjure/ui/store.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"

#include <algorithm>

namespace conjure::ui {

    namespace {

        bool store_origin_stages(change_origin origin) noexcept {
            return origin != change_origin::FRONTEND && origin != change_origin::DEFAULT;
        }

        // Assigns 'text' to 'buffer', also when 'text' views 'buffer' itself (a value read back and written again).
        void store_assign_text(std::string &buffer, std::string_view text) {
            if (text.data() == buffer.data() && text.size() == buffer.size()) {
                return;
            }
            buffer.assign(text.data(), text.size());
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // change_sink

    change_sink::change_sink() = default;

    change_sink::~change_sink() = default;

    void change_sink::on_conflict(const write_conflict &) {}

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    presentation_store::presentation_store(std::span<const member_layout> members) {
        // The memory budget's per-member figure (tools/portability/memory_budgets.json, the ui row).
        static_assert(sizeof(member_slot) == 128, "update the ui row of the memory budgets with the slot's size");
        CONJURE_ASSERT(
          members.size() < NO_MEMBER,
          "presentation_store: {} members, the limit is {}",
          members.size(),
          NO_MEMBER - 1
        );
        mSlots.resize(members.size());
        mPendingMembers.reserve(members.size());
        mChangedMembers.reserve(members.size());

        usize bufferCount = 0;
        for (const member_layout &member : members) {
            if (views_bytes(member.defaultValue.kind())) {
                ++bufferCount;
            }
        }
        mBuffers.resize(bufferCount);

        u32 nextBuffer = 0;
        for (usize index = 0; index < members.size(); ++index) {
            const member_layout &layout = members[index];
            member_slot &slot = mSlots[index];
            value_view initial = layout.defaultValue;
            slot.kind = initial.kind();
            slot.direction = layout.direction;
            slot.type = slot.kind == value_kind::ENUM ? layout.enumValues : 0;
            if (slot.kind == value_kind::STRING) {
                initial = value_view::of_string(initial.bytes().substr(0, MAX_STRING_BYTES));
            }
            if (const core::result<void> fits = check_value(initial, layout.enumValues, layout.record.get());
                !fits.has_value()) {
                CONJURE_ASSERT(false, "presentation_store: member {}'s default: {}", index, fits.get_error().message());
                initial = value_view::zero_of(slot.kind);
            }
            if (views_bytes(slot.kind)) {
                slot.type = nextBuffer;
                ++nextBuffer;
                byte_buffers &texts = mBuffers[slot.type];
                texts.record = layout.record;
                const usize most = slot.kind == value_kind::STRING ? MAX_STRING_BYTES : MAX_ENCODED_BYTES;
                for (std::string &buffer : texts.buffers) {
                    buffer.reserve(std::clamp<usize>(layout.capacity, 1u, most));
                }
            }
            store_value(
              slot,
              slot.published,
              views_bytes(slot.kind) ? mBuffers[slot.type].published : u8{0},
              initial
            );
            store_value(
              slot,
              slot.previous,
              views_bytes(slot.kind) ? mBuffers[slot.type].previous : u8{0},
              initial
            );
        }
    }

    presentation_store::~presentation_store() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    core::result<void> presentation_store::stage(
      member_index member,
      const value_view &value,
      change_origin origin,
      const change_cause &cause,
      u32 writerTag
    ) {
        if (mPublishing) {
            CONJURE_ASSERT(false, "presentation_store::stage is called by a change_sink during publish");
            return core::make_error(
              core::error_code::INVALID_STATE,
              "member {}: a store is not staged into while it publishes",
              member
            );
        }
        if (!store_origin_stages(origin)) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "member {}: a write of origin FRONTEND or DEFAULT is never staged",
              member
            );
        }
        CONJURE_TRY(check_write(member, value, false));
        member_slot &slot = mSlots[member];
        if (origin == change_origin::BACKEND && slot.direction == member_direction::OUTPUT) {
            return core::make_error(ui_error::READ_ONLY, "member {} is OUTPUT: Game code reads it only", member);
        }
        if (origin == change_origin::USER && slot.direction == member_direction::INPUT) {
            return core::make_error(ui_error::READ_ONLY, "member {} is INPUT: player input never writes it", member);
        }

        if ((slot.flags & member_flags::PENDING) != member_flags::NONE) {
            // A step-1 edit replaced by another writer in the same frame (19 5.2).
            if (slot.pendingOrigin == change_origin::USER && origin != change_origin::USER) {
                slot.flags |= member_flags::CONFLICT;
                slot.conflictCause = slot.pendingCause;
                slot.conflictWriterTag = slot.pendingWriterTag;
            }
        } else {
            slot.flags |= member_flags::PENDING;
            mPendingMembers.push_back(member);
        }

        store_value(slot, slot.pending, views_bytes(slot.kind) ? mBuffers[slot.type].pending : u8{0}, value);
        slot.pendingOrigin = origin;
        slot.pendingCause = cause;
        slot.pendingWriterTag = writerTag;
        return core::result<void>::success();
    }

    core::result<void> presentation_store::write_frontend(
      u64 frameIndex,
      member_index member,
      const value_view &value,
      const change_cause &cause,
      u32 writerTag
    ) {
        CONJURE_TRY(check_write(member, value, true));
        member_slot &slot = mSlots[member];
        const value_view published = read_published(member);
        if (values_equal(published, value)) {
            return core::result<void>::success();
        }

        if (views_bytes(slot.kind)) {
            // The old published buffer becomes previous; the value lands in the buffer previous held.
            byte_buffers &texts = mBuffers[slot.type];
            std::swap(texts.published, texts.previous);
            store_value(slot, slot.published, texts.published, value);
        } else {
            slot.previous = slot.published;
            store_value(slot, slot.published, 0, value);
        }

        if ((slot.flags & member_flags::CHANGED) == member_flags::NONE) {
            slot.flags |= member_flags::CHANGED;
            mChangedMembers.push_back(member);
        }
        slot.lastOrigin = change_origin::FRONTEND;
        slot.lastChangeFrame = frameIndex;
        slot.lastCause = cause;
        slot.writerTag = writerTag;
        return core::result<void>::success();
    }

    u32 presentation_store::publish(u64 frameIndex, instance_handle owner, change_sink &changes) {
        if (mPublishing) {
            CONJURE_ASSERT(false, "presentation_store::publish is called by a change_sink during publish");
            return 0;
        }
        for (const member_index member : mChangedMembers) {
            mSlots[member].flags &= ~member_flags::CHANGED;
        }
        mChangedMembers.clear();
        if (mPendingMembers.empty()) {
            return 0;
        }

        std::sort(mPendingMembers.begin(), mPendingMembers.end());
        mPublishing = true;
        u32 changed = 0;
        for (const member_index member : mPendingMembers) {
            member_slot &slot = mSlots[member];
            const bool conflict = (slot.flags & member_flags::CONFLICT) != member_flags::NONE;
            slot.flags &= ~(member_flags::PENDING | member_flags::CONFLICT);

            const bool isText = views_bytes(slot.kind);
            const u8 pendingBuffer = isText ? mBuffers[slot.type].pending : u8{0};
            const u8 publishedBuffer = isText ? mBuffers[slot.type].published : u8{0};
            const value_view staged = view_of(slot, slot.pending, pendingBuffer);
            const bool equal = values_equal(staged, view_of(slot, slot.published, publishedBuffer));
            if (conflict) {
                const write_conflict settled = {
                  .instance = owner,
                  .member = member,
                  .winnerOrigin = slot.pendingOrigin,
                  .winnerCause = slot.pendingCause,
                  .winnerTag = slot.pendingWriterTag,
                  .userCause = slot.conflictCause,
                  .userTag = slot.conflictWriterTag,
                  .published = !equal
                };
                changes.on_conflict(settled);
            }
            if (equal) {
                continue;   // the published value keeps its origin, cause and writer
            }

            if (isText) {
                byte_buffers &texts = mBuffers[slot.type];
                const u8 oldPrevious = texts.previous;
                texts.previous = texts.published;
                texts.published = texts.pending;
                texts.pending = oldPrevious;
            } else {
                slot.previous = slot.published;
                slot.published = slot.pending;
            }
            slot.lastOrigin = slot.pendingOrigin;
            slot.lastCause = slot.pendingCause;
            slot.writerTag = slot.pendingWriterTag;
            slot.lastChangeFrame = frameIndex;
            slot.flags |= member_flags::CHANGED;
            mChangedMembers.push_back(member);
            ++changed;

            const published_change change = {
              .instance = owner,
              .member = member,
              .origin = slot.lastOrigin,
              .cause = slot.lastCause,
              .writerTag = slot.writerTag
            };
            changes.on_published(change);
        }
        mPendingMembers.clear();
        mPublishing = false;
        return changed;
    }

    value_view presentation_store::read_backend(member_index member) const noexcept {
        if (member >= mSlots.size()) {
            CONJURE_ASSERT(false, "presentation_store: no member {} (the store holds {})", member, mSlots.size());
            return value_view::of_bool(false);
        }
        const member_slot &slot = mSlots[member];
        if ((slot.flags & member_flags::PENDING) != member_flags::NONE) {
            return view_of(slot, slot.pending, views_bytes(slot.kind) ? mBuffers[slot.type].pending : u8{0});
        }
        return view_of(slot, slot.published, views_bytes(slot.kind) ? mBuffers[slot.type].published : u8{0});
    }

    value_view presentation_store::read_published(member_index member) const noexcept {
        if (member >= mSlots.size()) {
            CONJURE_ASSERT(false, "presentation_store: no member {} (the store holds {})", member, mSlots.size());
            return value_view::of_bool(false);
        }
        const member_slot &slot = mSlots[member];
        return view_of(slot, slot.published, views_bytes(slot.kind) ? mBuffers[slot.type].published : u8{0});
    }

    value_view presentation_store::read_previous(member_index member) const noexcept {
        if (member >= mSlots.size()) {
            CONJURE_ASSERT(false, "presentation_store: no member {} (the store holds {})", member, mSlots.size());
            return value_view::of_bool(false);
        }
        const member_slot &slot = mSlots[member];
        return view_of(slot, slot.previous, views_bytes(slot.kind) ? mBuffers[slot.type].previous : u8{0});
    }

    member_flags presentation_store::flags(member_index member) const noexcept {
        return member < mSlots.size() ? mSlots[member].flags : member_flags::NONE;
    }

    change_origin presentation_store::last_origin(member_index member) const noexcept {
        return member < mSlots.size() ? mSlots[member].lastOrigin : change_origin::DEFAULT;
    }

    change_cause presentation_store::last_cause(member_index member) const noexcept {
        if (member >= mSlots.size()) {
            return {};
        }
        const member_slot &slot = mSlots[member];
        return (slot.flags & member_flags::PENDING) != member_flags::NONE ? slot.pendingCause : slot.lastCause;
    }

    u32 presentation_store::last_writer(member_index member) const noexcept {
        if (member >= mSlots.size()) {
            return 0;
        }
        const member_slot &slot = mSlots[member];
        return (slot.flags & member_flags::PENDING) != member_flags::NONE ? slot.pendingWriterTag : slot.writerTag;
    }

    u64 presentation_store::last_change_frame(member_index member) const noexcept {
        return member < mSlots.size() ? mSlots[member].lastChangeFrame : 0;
    }

    value_kind presentation_store::kind_of(member_index member) const noexcept {
        return member < mSlots.size() ? mSlots[member].kind : value_kind::BOOL;
    }

    member_direction presentation_store::direction_of(member_index member) const noexcept {
        return member < mSlots.size() ? mSlots[member].direction : member_direction::SHARED;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    core::result<void> presentation_store::check_write(
      member_index member,
      const value_view &value,
      bool frontend
    ) const {
        if (member >= mSlots.size()) {
            return core::make_error(
              ui_error::UNKNOWN_MEMBER,
              "no member {} (the store holds {})",
              member,
              mSlots.size()
            );
        }
        const member_slot &slot = mSlots[member];
        if (value.kind() != slot.kind) {
            return core::make_error(
              ui_error::KIND_MISMATCH,
              "member {} is {}, the value is {}",
              member,
              value_kind_name(slot.kind),
              value_kind_name(value.kind())
            );
        }
        if (frontend && slot.direction == member_direction::INPUT) {
            return core::make_error(ui_error::READ_ONLY, "member {} is INPUT: the frontend reads it only", member);
        }
        const record_type *record = views_bytes(slot.kind) ? mBuffers[slot.type].record.get() : nullptr;
        if (const core::result<void> fits = check_value(value, slot.type, record); !fits.has_value()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "member {}: {}",
              member,
              fits.get_error().message()
            );
        }
        return core::result<void>::success();
    }

    void presentation_store::store_value(member_slot &slot, inline_value &cell, u8 buffer, const value_view &value) {
        if (views_bytes(slot.kind)) {
            store_assign_text(mBuffers[slot.type].buffers[buffer], value.bytes());
            return;
        }
        cell = value.inline_bytes();
    }

    value_view presentation_store::view_of(const member_slot &slot, const inline_value &cell, u8 buffer) const {
        return views_bytes(slot.kind) ? value_view::of_bytes(slot.kind, mBuffers[slot.type].buffers[buffer])
                                      : value_view::of_inline(slot.kind, cell);
    }
}
