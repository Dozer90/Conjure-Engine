#include "conjure/editor/undo_stack.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/core/json/value.h"

#include <algorithm>
#include <format>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace conjure::editor {

    namespace {
        /// <summary>
        /// About what 'root' would take as JSON text, without writing that text: the arguments of one step can hold
        /// megabytes, and a drag measures its step every frame. Walks with its own stack, as documents may nest to
        /// any depth.
        /// </summary>
        [[nodiscard]] usize approximate_size(const core::json::value &root) {
            constexpr usize NULL_SIZE = 4;
            constexpr usize BOOL_SIZE = 5;
            constexpr usize NUMBER_SIZE = 8;
            constexpr usize ENDS_SIZE = 2;      // the quotes of a string, the brackets of an array or an object
            constexpr usize KEY_SIZE = 3;       // the quotes and the colon of a key
            usize bytes = 0;
            std::vector<core::json::value> pending = {root};
            while (!pending.empty()) {
                const core::json::value item = pending.back();
                pending.pop_back();
                switch (item.type()) {
                    case core::json::json_type::NULL_VALUE:
                        bytes += NULL_SIZE;
                        break;
                    case core::json::json_type::BOOL:
                        bytes += BOOL_SIZE;
                        break;
                    case core::json::json_type::NUMBER:
                        bytes += NUMBER_SIZE;
                        break;
                    case core::json::json_type::STRING:
                        bytes += item.as_string().size() + ENDS_SIZE;
                        break;
                    case core::json::json_type::ARRAY:
                        bytes += ENDS_SIZE + item.size();
                        for (const core::json::value element : item) {
                            pending.push_back(element);
                        }
                        break;
                    case core::json::json_type::OBJECT:
                        bytes += ENDS_SIZE + item.size();
                        for (const auto [key, member] : item.members()) {
                            bytes += key.size() + KEY_SIZE;
                            pending.push_back(member);
                        }
                        break;
                }
            }
            return bytes;
        }

    }

    usize support::json_bytes(const core::json::value &root) {
        return approximate_size(root);
    }

    namespace {

        [[nodiscard]] usize memory_of(const command_inverse &inverse) {
            // Both directions share the same links. Charge them only once.
            return inverse.name.size() + approximate_size(inverse.args.root()) + support::link_bytes(inverse.links) +
              support::folder_memory(inverse.fileEdit);
        }

        [[nodiscard]] usize memory_of(const command_request &replay) {
            return replay.name.size() + approximate_size(replay.args.root());
        }

        [[nodiscard]] bool holds_links(const undo_entry &entry) noexcept {
            return std::ranges::any_of(entry.undo, [](const command_inverse &inverse) {
                return inverse.links != nullptr;
            });
        }

        /// <summary>
        /// The bytes of the files these requests keep on disk, each file once.
        /// </summary>
        [[nodiscard]] u64 disk_of(
          std::span<const command_inverse> inverses,
          std::span<const command_request> replays
        ) {
            std::vector<const undo_payload *> counted = {};
            const auto count = [&](std::span<const std::shared_ptr<undo_payload>> payloads) {
                for (const std::shared_ptr<undo_payload> &payload : payloads) {
                    counted.push_back(payload.get());
                }
            };
            for (const command_inverse &inverse : inverses) {
                count(inverse.payloads);
            }
            for (const command_request &replay : replays) {
                count(replay.payloads);
            }
            // Both directions of a step name the same files.
            std::sort(counted.begin(), counted.end());
            counted.erase(std::unique(counted.begin(), counted.end()), counted.end());
            u64 bytes = 0;
            for (const undo_payload *payload : counted) {
                bytes += payload->byte_size();
            }
            return bytes;
        }

        /// <summary>
        /// Deletes the files that nothing needs once this step, which is undone, cannot be redone: the copies of files
        /// the undo has put back, and what the undo of a drop took out of the project. A drop never overwrites, so its
        /// files are copies of what was dropped. Any other step may hold the only copy of what it brought. A step that
        /// was left alone has put nothing back.
        /// </summary>
        void discard_for_redo(const undo_entry &entry) noexcept {
            const auto discard = [isDrop = entry.independent](const auto &request) {
                if (support::was_left_alone(request.fileEdit)) {
                    return;
                }
                for (const std::shared_ptr<undo_payload> &payload : request.payloads) {
                    const undo_payload_use use = payload->use();
                    if (use == undo_payload_use::COPY || (isDrop && use == undo_payload_use::REDO)) {
                        payload->discard();
                    }
                }
            };
            std::ranges::for_each(entry.undo, discard);
            std::ranges::for_each(entry.redo, discard);
        }

        void expire_all(std::span<const std::shared_ptr<undo_payload>> payloads) noexcept {
            for (const std::shared_ptr<undo_payload> &payload : payloads) {
                payload->expire();
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_entry

    std::string_view undo_entry::single_command_name() const noexcept {
        if (redo.size() != 1) {
            return "";
        }
        return redo.front().name;
    }

    void undo_entry::expire_files() const noexcept {
        for (const command_inverse &inverse : undo) {
            expire_all(inverse.payloads);
        }
        for (const command_request &replay : redo) {
            expire_all(replay.payloads);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // undo_stack

    undo_stack::undo_stack() = default;
    undo_stack::~undo_stack() = default;

    usize undo_stack::measure(const undo_entry &entry) {
        usize bytes = entry.label.size();
        for (const command_inverse &inverse : entry.undo) {
            bytes += memory_of(inverse);
        }
        for (const command_request &replay : entry.redo) {
            bytes += memory_of(replay);
        }
        return bytes;
    }

    undo_size undo_stack::size_of(const undo_entry &entry) {
        undo_size size = {};
        size.memory = measure(entry);
        size.disk = disk_of(entry.undo, entry.redo);
        return size;
    }

    undo_size undo_stack::size_of(
      std::string_view label,
      const command_request &replay,
      const command_inverse &inverse
    ) {
        undo_size size = {};
        size.memory = label.size() + memory_of(replay) + memory_of(inverse);
        size.disk = disk_of(std::span(&inverse, 1), std::span(&replay, 1));
        return size;
    }

    undo_push undo_stack::record(
      command_request replay,
      command_inverse inverse,
      std::string_view label,
      u32 clientId,
      u64 coalesceKey
    ) {
        if (mFrozen) {
            return undo_push::IGNORED;
        }
        order_edits(clientId);
        replay.clientId = clientId;
        mEdited = true;
        replay.coalesceKey = coalesceKey;

        if (undo_entry *transaction = find_transaction(clientId); transaction != nullptr) {
            // Coalescing inside the transaction: a drag that keeps re-issuing the same command with the same
            // key replaces the last replay and keeps the first inverse, so a gizmo session is one step, not
            // one per frame.
            if (
              coalesceKey != 0 && !transaction->redo.empty() && transaction->redo.back().coalesceKey == coalesceKey &&
              transaction->redo.back().name == replay.name &&
              transaction->redo.back().links == nullptr && replay.links == nullptr &&
              support::merge_file_edits(transaction->redo.back(), replay)
            ) {
                transaction->redo.back() = std::move(replay);
                expire_all(inverse.payloads);       // a state in the middle of the drag
                return undo_push::RECORDED;
            }
            transaction->undo.push_back(std::move(inverse));
            transaction->redo.push_back(std::move(replay));
            transaction->recordedLabels.emplace_back(label);
            if (transaction->label.empty()) {
                transaction->label = std::string(label);
            }
            return undo_push::RECORDED;
        }

        // Coalescing: the top undoable entry has the same non-zero key and the same single command.
        if (coalesceKey != 0 && mCursor > 0 && mCursor == mEntries.size()) {
            auto &row = mEntries[mCursor - 1];
            if (row.use_count() > 1 && row->coalesceKey == coalesceKey && row->clientId == clientId) {
                row = std::make_shared<undo_entry>(*row);
            }
            undo_entry &top = *row;
            const bool sameKey = top.coalesceKey == coalesceKey && top.clientId == clientId;
            // Creation and removal may replace handles each time. Keep the archive identities in
            // order, still as a single step. Only ordinary, file-free history pairs can join here.
            const auto carriesLinks = [](const command_request &part) {
                return part.links != nullptr;
            };
            const bool keepPairs = sameKey && !top.redo.empty() &&
              (carriesLinks(replay) || std::ranges::any_of(top.redo, carriesLinks));
            if (keepPairs && top.undo.size() == top.redo.size()) {
                const auto local = [](const auto &part) {
                    return part.fileEdit == nullptr && part.payloads.empty();
                };
                const auto matchesReplay = [&](const command_request &part) {
                    return local(part) && part.name == replay.name;
                };
                const usize added = memory_of(inverse) + memory_of(replay);
                const auto combined = with_links(
                  {top.byteSize + added, top.diskBytes}, std::span(&inverse, 1), std::span(&replay, 1), true
                );
                if (local(inverse) && local(replay) && std::ranges::all_of(top.undo, local) &&
                    std::ranges::all_of(top.redo, matchesReplay) && fits(combined)) {
                    top.undo.push_back(std::move(inverse));
                    top.redo.push_back(std::move(replay));
                    top.byteSize += added;
                    mBytes += added;
                    ++mRevision;
                    evict();
                    return undo_push::RECORDED;
                }
            }
            const bool matches = sameKey && !keepPairs && top.single_command_name() == replay.name;
            undo_size merged = {};
            if (matches) {
                merged.memory = top.byteSize - memory_of(top.redo.front()) + memory_of(replay);
                merged.disk = disk_of(top.undo, std::span(&replay, 1));
            }
            // Asked in this order: merge_file_edits() already changes the entry.
            if (matches && fits(with_links(merged, top.undo, std::span(&replay, 1))) &&
                support::merge_file_edits(top.redo.front(), replay)) {
                subtract_size(top);
                top.redo.front() = std::move(replay);
                expire_all(inverse.payloads);
                top.byteSize = merged.memory;
                top.diskBytes = merged.disk;
                mBytes += top.byteSize;
                mDiskBytes += top.diskBytes;
                ++mRevision;
                evict();
                return undo_push::RECORDED;
            }
        }

        undo_entry entry = {};
        entry.label = std::string(label);
        entry.undo.push_back(std::move(inverse));
        entry.redo.push_back(std::move(replay));
        entry.coalesceKey = coalesceKey;
        entry.clientId = clientId;
        return push_entry(std::move(entry));
    }

    undo_push undo_stack::push(undo_entry entry) {
        if (mFrozen || (entry.undo.empty() && entry.redo.empty())) {
            return undo_push::IGNORED;
        }
        // A complete entry bypasses its own group too, in particular the files kept at Stop.
        split_client_groups();
        return push_entry(std::move(entry));
    }

    bool undo_stack::can_undo_locally() const noexcept {
        return can_undo() || has_client_edits();
    }

    bool undo_stack::can_redo_locally() const noexcept {
        return can_redo() && !has_client_edits();
    }

    bool undo_stack::has_client_edits() const noexcept {
        return std::ranges::any_of(mTransactions, [](const auto &group) {
            return group.first != 0 && !group.second.undo.empty();
        });
    }

    // A standalone stack has no dispatcher and its caller controls the ordering.
    void undo_stack::order_edits(u32 clientId) {
        if (mContext == nullptr || mTransactions.empty()) {
            return;
        }
        std::erase(mInterrupted, clientId);
        for (usize index = 0; index < mTransactions.size();) {
            const u32 other = mTransactions[index].first;
            if (other == 0 || other == clientId || std::ranges::find(mInterrupted, other) != mInterrupted.end()) {
                ++index;
                continue;
            }
            undo_entry next = {};
            next.clientId = other;
            next.label = mTransactions[index].second.label;
            // Ending moves the entry out and erases this index. Use the usual size limits and warnings.
            (void) mContext->end_transaction(other);
            mTransactions.emplace_back(other, std::move(next));
            mInterrupted.push_back(other);
        }
    }

    core::result<void> undo_stack::begin_transaction(std::string_view label, u32 clientId) {
        if (find_transaction(clientId) != nullptr) {
            return core::make_error(
              protocol_error_code::INVALID_REQUEST,
              std::format("client {} already has an open transaction", clientId)
            );
        }
        undo_entry entry = {};
        entry.label = std::string(label);
        entry.clientId = clientId;
        mTransactions.emplace_back(clientId, std::move(entry));
        return core::result<void>::success();
    }

    core::result<undo_push> undo_stack::end_transaction(u32 clientId) {
        const auto position = std::find_if(mTransactions.begin(), mTransactions.end(), [clientId](const auto &pair) {
            return pair.first == clientId;
        });
        if (position == mTransactions.end()) {
            return core::make_error(
              protocol_error_code::INVALID_REQUEST,
              std::format("client {} has no open transaction", clientId)
            );
        }
        undo_entry entry = std::move(position->second);
        mTransactions.erase(position);
        std::erase(mInterrupted, clientId);
        if (entry.undo.empty() && entry.redo.empty()) {
            return undo_push::IGNORED;
        }
        return push_entry(std::move(entry));
    }

    namespace {
        [[nodiscard]] bool restored_volume_pair(core::json::value before, core::json::value after) {
            const auto pair = [](core::json::value root) {
                return root.is_object() && root.size() == 1 && root["sets"].is_array() && root["sets"].size() == 2;
            };
            if (!pair(before) || !pair(after)) {
                return false;
            }
            // set_many builds the inverse in reverse order. Allow exactly the two complete numeric
            // vectors that a pin edits, with no reference remapping or other neighbouring changes.
            const auto size = after["sets"][0];
            const auto offset = after["sets"][1];
            const auto vector = [](core::json::value item) {
                const auto values = item["value"];
                return item.is_object() && item.size() == 3 && values.is_array() && values.size() == 3 &&
                  values[0].is_number() && values[1].is_number() && values[2].is_number();
            };
            return vector(size) && vector(offset) && !size["entity"].as_string().empty() &&
              size["entity"] == offset["entity"] &&
              size["path"].as_string() == "conjure.renderer.post_process_volume.size" &&
              offset["path"].as_string() == "conjure.renderer.post_process_volume.offset" &&
              size == before["sets"][1] && offset == before["sets"][0];
        }
    }

    bool undo_stack::discard_restored_step(u32 clientId, u64 coalesceKey) {
        undo_entry *entry = find_transaction(clientId);
        if (mFrozen || coalesceKey == 0 || entry == nullptr || entry->clientId != clientId ||
          entry->undo.size() != 1 || entry->redo.size() != 1) {
            return false;
        }
        const command_inverse &inverse = entry->undo.front();
        const command_request &replay = entry->redo.front();
        if (replay.clientId != clientId || replay.coalesceKey != coalesceKey ||
          replay.name != inverse.name ||
          inverse.fileEdit || replay.fileEdit || inverse.links || replay.links ||
          !inverse.payloads.empty() || !replay.payloads.empty()) {
            return false;
        }
        // Coalescing kept the first inverse and the final replay. A turn must restore the exact
        // quaternion, even its sign. Match the complete arguments to exclude effects such as entityRefs.
        const core::json::value before = inverse.args.root();
        const auto after = replay.args.root();
        const auto value = before["value"];
        const bool rotation = before["path"].as_string() == "transform.rotation" &&
          value.is_array() && value.size() == 4 && value[0].is_number() && value[1].is_number() &&
          value[2].is_number() && value[3].is_number();
        const bool restored = inverse.name == "component.set" && before.is_object() && before.size() == 3 &&
          !before["entity"].as_string().empty() && !before["path"].as_string().empty() &&
          (value.is_number() || rotation) && before == after;
        if (!restored && !(inverse.name == "component.set_many" && restored_volume_pair(before, after))) {
            return false;
        }
        entry->undo.clear();
        entry->redo.clear();
        return true;
    }

    const undo_entry *undo_stack::transaction_of(u32 clientId) const noexcept {
        for (const auto &pair : mTransactions) {
            if (pair.first == clientId) {
                return &pair.second;
            }
        }
        return nullptr;
    }

    bool undo_stack::has_transaction(u32 clientId) const noexcept {
        return transaction_of(clientId) != nullptr;
    }

    std::shared_ptr<const undo_entry> undo_stack::begin_replay(bool undo) {
        if (undo ? !can_undo() : !can_redo()) {
            return nullptr;
        }
        ++mRevision;
        const usize index = undo ? --mCursor : mCursor++;
        return mEntries[index];
    }

    std::optional<undo_entry> undo_stack::pop_for_undo() {
        const auto entry = begin_replay(true);
        return entry ? std::optional<undo_entry>(*entry) : std::nullopt;
    }

    std::optional<undo_entry> undo_stack::pop_for_redo() {
        const auto entry = begin_replay(false);
        return entry ? std::optional<undo_entry>(*entry) : std::nullopt;
    }

    bool undo_stack::discard_at_cursor(bool afterUndo) {
        usize index = 0;
        if (afterUndo) {
            if (mCursor >= mEntries.size()) {
                return false;
            }
            index = mCursor;
        } else {
            if (mCursor == 0) {
                return false;
            }
            index = mCursor - 1;
            --mCursor;
        }
        forget_save_point();   // replay could not restore the document on the other side of this step
        subtract_size(*mEntries[index]);
        mEntries.erase(mEntries.begin() + static_cast<isize>(index));
        release_unused_links();
        ++mRevision;
        return true;
    }

    usize undo_stack::drop_redo_tail() {
        usize dropped = 0;
        const usize blockedAt = mCursor;
        while (mEntries.size() > mCursor) {
            drop_last_redo(blockedAt, false);
            ++dropped;
        }
        if (dropped != 0) {
            ++mRevision;
        }
        release_unused_links();
        return dropped;
    }

    usize undo_stack::settle_step(bool afterUndo) {
        if (afterUndo ? mCursor >= mEntries.size() : mCursor == 0) {
            return 0;
        }
        undo_entry &entry = *mEntries[afterUndo ? mCursor : mCursor - 1];
        const u64 before = u64{entry.byteSize} + entry.diskBytes;
        subtract_size(entry);
        add_size(entry);
        if (mLinks != nullptr && is_over_size()) {
            trim_links();
        }
        // A rollback may have needed a new alias for an older archive at the limit. Only a
        // growing step, a successful append or a lowered limit may take that history away.
        if (u64{entry.byteSize} + entry.diskBytes <= before) {
            return 0;
        }
        usize dropped = 0;
        const usize blockedAt = mCursor;
        while (is_over_size() && mEntries.size() > mCursor) {
            drop_last_redo(blockedAt, true);
            ++dropped;
        }
        if (dropped != 0) {
            ++mRevision;
        }
        // The redone entry stays, and what the loop above put after it.
        const usize keep = afterUndo ? 0 : 1 + (mCursor - blockedAt);
        while (is_over_size() && mCursor > keep) {
            subtract_size(*mEntries.front());
            mEntries.front()->expire_files();
            mSavedAtStart = mSaved.lock() == mEntries.front();
            mEntries.pop_front();
            --mCursor;
            ++mRevision;
        }
        release_unused_links();
        return dropped;
    }

    bool undo_stack::keep_failed_step(bool afterUndo) {
        if (afterUndo ? mCursor >= mEntries.size() : mCursor == 0) {
            return false;
        }
        if (mRetryRevision == mRevision && mRetryUndo == afterUndo) {
            discard_at_cursor(afterUndo);
            return false;
        }
        put_back_step(afterUndo);
        mRetryRevision = mRevision + 1;   // pop_for_undo / pop_for_redo advances the revision once
        mRetryUndo = afterUndo;
        return true;
    }

    void undo_stack::put_back_step(bool afterUndo) {
        if (afterUndo ? mCursor >= mEntries.size() : mCursor == 0) {
            return;
        }
        if (afterUndo) {
            ++mCursor;
        } else {
            --mCursor;
        }
        ++mRevision;
    }

    void undo_stack::set_frozen(bool frozen) noexcept {
        if (frozen == mFrozen) {
            return;
        }
        if (!frozen) {
            // A failed batch in Play can also recreate entities. Those ids belong only to that session.
            mLinks = std::move(mBeforePlay);
            mLinksTrimmed = false;
        }
        if (mContext != nullptr) {
            support::freeze_links(*mContext, frozen, mEdited);
            mEdited = false;
        }
        mFrozen = frozen;
        if (frozen) {
            mBeforePlay = std::move(mLinks);
        } else if (mLinks != nullptr) {
            // Stop refreshes existing identities. Without a new edit, an archive that
            // needed an extra mapping after rollback still owns its Undo.
            if (is_over_size()) {
                trim_links();
            }
            release_unused_links();
        }
        if (!frozen && std::exchange(mLimitLowered, false)) {
            evict(false, true);
        }
    }

    // A limit that did not go down drops nothing: a redone entry above it (settle_step) may hold the only copy of a
    // file.

    void undo_stack::set_byte_budget(usize bytes) noexcept {
        const bool isLower = bytes < mByteBudget;
        mByteBudget = bytes;
        evict(false, isLower);
    }

    void undo_stack::set_limits(usize steps, u64 sizeBytes) noexcept {
        set_max_depth(steps);
        set_size_limit(sizeBytes);
    }

    void undo_stack::set_size_limit(u64 bytes) noexcept {
        const bool isLower = bytes < mSizeLimit;
        mSizeLimit = bytes;
        evict(false, isLower);
    }

    void undo_stack::set_max_depth(usize depth) noexcept {
        mMaxDepth = std::max<usize>(depth, 1);
        evict(true, false);
    }

    std::vector<const undo_entry *> undo_stack::entries() const {
        std::vector<const undo_entry *> list = {};
        list.reserve(mEntries.size());
        for (const auto &entry : mEntries) {
            list.push_back(entry.get());
        }
        return list;
    }

    void undo_stack::mark_saved() noexcept {
        forget_save_point();
        // A save in the middle of a group has no cursor of its own. If it ends here the next
        // edit or replay will remember the finished group while the document is still clean.
        if (std::ranges::any_of(mTransactions, [](const auto &group) { return !group.second.undo.empty(); })) {
            return;
        }
        mSavedAtStart = mCursor == 0;
        if (!mSavedAtStart) {
            const auto &row = mEntries[mCursor - 1];
            row->coalesceKey = 0;
            mSaved = row;
        }
    }

    bool undo_stack::at_save_point() const noexcept {
        return mCursor == 0 ? mSavedAtStart : mSaved.lock() == mEntries[mCursor - 1];
    }

    void undo_stack::forget_save_point() noexcept {
        mSaved.reset();
        mSavedAtStart = false;
    }

    void undo_stack::clear() {
        start_new();
        mTransactions.clear();
        mInterrupted.clear();
    }

    void undo_stack::start_new() {
        mLinks.reset();
        mBeforePlay.reset();
        mEdited = false;
        for (const auto &entry : mEntries) {
            entry->expire_files();
        }
        mEntries.clear();
        forget_save_point();
        for (auto &pair : mTransactions) {
            pair.second.expire_files();
            pair.second.undo.clear();
            pair.second.redo.clear();
        }
        mCursor = 0;
        mBytes = 0;
        mDiskBytes = 0;
        ++mRevision;
    }

    usize undo_stack::memory_budget() const noexcept {
        return static_cast<usize>(std::min(u64{mByteBudget}, mSizeLimit));
    }

    bool undo_stack::fits(const undo_size &size) const noexcept {
        return size.memory <= mByteBudget && size.total() <= mSizeLimit;
    }

    void undo_stack::set_source_resolver(std::function<undo_source(u32)> resolver) {
        mSourceOf = std::move(resolver);
    }

    undo_size undo_stack::with_links(
      undo_size size,
      std::span<const command_inverse> inverses,
      std::span<const command_request> replays,
      bool keepTop
    ) const {
        if (mLinks == nullptr || mFrozen) {
            return size;
        }
        // The whole table is a cheap upper bound. Only inspect the actual arguments when
        // that bound would refuse the edit, split a transaction or prevent a merge.
        const usize all = support::history_bytes(mLinks);
        if (fits({size.memory + all, size.disk})) {
            size.memory += all;
        } else {
            const usize first = keepTop ? mEntries.size() - 1 : mEntries.size();
            size.memory += support::history_bytes(retained_links(first, inverses, replays));
        }
        return size;
    }

    void undo_stack::trim_links() {
        if (mLinks != nullptr && !mFrozen && !mLinksTrimmed) {
            mLinks = retained_links(0, {}, {});
            mLinksTrimmed = true;
            release_unused_links();
        }
    }

    undo_push undo_stack::push_entry(undo_entry entry) {
        mEdited = true;
        // A new record discards the redo tail. A deletion whose undo is blocked stays in effect, so it stays a step.
        const usize blockedAt = mCursor;
        while (mEntries.size() > mCursor) {
            drop_last_redo(blockedAt, true);
        }
        // Who made it, told now: the client may be gone by the time the entry is shown.
        if (mSourceOf) {
            entry.source = mSourceOf(entry.clientId);
        } else {
            entry.source = entry.clientId == 0 ? undo_source::EDITOR : undo_source::CLIENT;
        }
        // Charge the displayed label, including any split suffix. Each command was admitted with
        // its own name. Try that name before splitting or treating it as a command that no longer fits.
        auto labels = std::move(entry.recordedLabels);
        const auto fitsStep = [&](undo_entry &step, usize index) {
            if (fits(with_links(size_of(step), step.undo, step.redo))) {
                return true;
            }
            if (index >= labels.size() || labels[index].size() >= step.label.size()) {
                return false;
            }
            undo_size size = size_of(step);
            size.memory -= step.label.size() - labels[index].size();
            if (!fits(with_links(size, step.undo, step.redo))) {
                return false;
            }
            step.label = std::move(labels[index]);
            return true;
        };
        if (fitsStep(entry, 0)) {
            append(std::move(entry));
            evict();
            return undo_push::RECORDED;
        }
        // Too large for one step. As one step per command it loses only what the room is needed for.
        const usize count = entry.undo.size();
        if (count < 2 || entry.redo.size() != count) {
            entry.expire_files();
            start_new();
            return undo_push::TOO_LARGE;
        }
        undo_push outcome = undo_push::SPLIT;
        for (usize index = 0; index < count; ++index) {
            undo_entry step = {};
            step.label = std::format("{} ({} of {})", entry.label, index + 1, count);
            step.undo.push_back(std::move(entry.undo[index]));
            step.redo.push_back(std::move(entry.redo[index]));
            step.clientId = entry.clientId;
            step.source = entry.source;
            step.independent = entry.independent;
            if (fitsStep(step, index)) {
                append(std::move(step));
            } else {
                // The limits were lowered after the command ran.
                step.expire_files();
                start_new();
                outcome = undo_push::TOO_LARGE;
            }
        }
        // A later part of a split entry can still need an alias. Prune once all parts are visible.
        evict();
        return outcome;
    }

    void undo_stack::append(undo_entry entry) {
        add_size(entry);
        mEntries.push_back(std::make_shared<undo_entry>(std::move(entry)));
        mCursor = mEntries.size();
        ++mRevision;
    }

    // The oldest step, or with only redo steps left the last of them: each needs those before it.
    void undo_stack::drop_oldest() {
        if (mCursor > 0) {
            const undo_entry &oldest = *mEntries.front();
            mLinksTrimmed = mLinksTrimmed && !holds_links(oldest);
            subtract_size(oldest);
            oldest.expire_files();
            mSavedAtStart = mSaved.lock() == mEntries.front();
            mEntries.pop_front();
            --mCursor;
        } else {
            drop_last_redo(mCursor, true);
        }
        ++mRevision;
    }

    // How many of the oldest steps have to go so that the rest and the identities it still names fit; those before the
    // cursor at most. Naming them reads the arguments of every step that stays, so it is not done once for each step
    // that goes: today's table bounds the number from above, and halving finds the smallest.
    usize undo_stack::steps_over_size() const {
        const auto rest = [this](usize first) {
            undo_size size = {mBytes, mDiskBytes};
            for (usize index = 0; index < first; ++index) {
                size.memory -= mEntries[index]->byteSize;
                size.disk -= mEntries[index]->diskBytes;
            }
            return size;
        };
        const auto fitsWith = [this](undo_size size, const std::shared_ptr<link_history> &links) {
            size.memory += support::history_bytes(links);
            return fits(size);
        };
        usize enough = 1;
        while (enough < mCursor && !fitsWith(rest(enough), mLinks)) {
            ++enough;
        }
        usize few = 0;
        while (enough - few > 1) {
            const usize middle = few + (enough - few) / 2;
            if (fitsWith(rest(middle), retained_links(middle, {}, {}))) {
                enough = middle;
            } else {
                few = middle;
            }
        }
        return enough;
    }

    void undo_stack::evict(bool byDepth, bool bySize) {
        while (byDepth && mEntries.size() > mMaxDepth) {
            drop_oldest();
        }
        if (bySize && mFrozen) {
            // The table of identities can't be trimmed before Stop, so steps would go for rows that nobody needs.
            mLimitLowered = true;
            bySize = false;
        }
        while (bySize && !mEntries.empty() && !fits({mBytes, mDiskBytes})) {
            drop_oldest();
        }
        // The steps themselves fit now. Obsolete rows go before a further step does: the step just admitted must still
        // be undoable.
        while (bySize && !mEntries.empty() && is_over_size()) {
            trim_links();
            if (is_over_size()) {
                for (usize left = mCursor > 0 ? steps_over_size() : 1; left > 0; --left) {
                    drop_oldest();
                }
                // The number counted on the rows of the steps that went.
                mLinksTrimmed = mLinksTrimmed && !is_over_size();
            }
        }
        release_unused_links();
    }

    void undo_stack::release_unused_links() noexcept {
        if (mEntries.empty() && mTransactions.empty() && !mFrozen) {
            mLinks.reset();
            mEdited = false;
        }
    }

    // Takes the last entry off the redo tail and deletes its files if it 'expires'. The restores in it that are still
    // blocked become an entry of their own at 'blockedAt', the cursor before the tail began to go: the oldest edit is
    // the last to come here.
    void undo_stack::drop_last_redo(usize blockedAt, bool expires) {
        auto row = std::move(mEntries.back());
        // Only a blocked restore can move commands out of a row still held by the dispatcher.
        if (row.use_count() > 1 && std::ranges::any_of(row->undo, [](const command_inverse &inverse) {
                return support::was_left_alone(inverse.fileEdit);
            })) {
            row = std::make_shared<undo_entry>(*row);
        }
        undo_entry &entry = *row;
        mLinksTrimmed = mLinksTrimmed && !holds_links(entry);
        subtract_size(entry);
        mEntries.pop_back();
        undo_entry blocked = support::take_blocked_restores(entry);
        if (expires) {
            entry.expire_files();
        } else {
            discard_for_redo(entry);
        }
        if (blocked.undo.empty()) {
            return;
        }
        add_size(blocked);
        mEntries.insert(
          mEntries.begin() + static_cast<isize>(blockedAt), std::make_shared<undo_entry>(std::move(blocked))
        );
        ++mCursor;
    }

    usize undo_stack::byte_size() const noexcept {
        return mBytes + support::history_bytes(mLinks) + support::history_bytes(mBeforePlay);
    }

    bool undo_stack::is_over_size() const noexcept {
        return byte_size() > mByteBudget || total_size() > mSizeLimit;
    }

    void undo_stack::add_size(undo_entry &entry) {
        const undo_size size = size_of(entry);
        entry.byteSize = size.memory;
        entry.diskBytes = size.disk;
        mBytes += size.memory;
        mDiskBytes += size.disk;
    }

    void undo_stack::subtract_size(const undo_entry &entry) {
        mBytes -= entry.byteSize;
        mDiskBytes -= entry.diskBytes;
    }

    undo_entry *undo_stack::find_transaction(u32 clientId) noexcept {
        for (auto &pair : mTransactions) {
            if (pair.first == clientId) {
                return &pair.second;
            }
        }
        return nullptr;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // transaction_scope

    transaction_scope::transaction_scope(undo_stack &stack, std::string_view label, u32 clientId) :
        mStack(&stack),
        mClientId(clientId) {
        mActive = stack.begin_transaction(label, clientId).has_value();
    }

    transaction_scope::~transaction_scope() {
        end();
    }

    void transaction_scope::end() {
        if (!mActive) {
            return;
        }
        mActive = false;
        const core::result<undo_push> ended = mStack->end_transaction(mClientId);
        if (!ended.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "transaction_scope: {}", ended.get_error().message());
        }
    }
}
