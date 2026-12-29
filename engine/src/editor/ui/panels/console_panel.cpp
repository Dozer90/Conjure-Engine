#include "conjure/editor/ui/panels/console_panel.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/console_buffer.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view CONSOLE_PANEL_STRIP_KEY = "tools";

        // Independent ticks, in the order shown in Levels.
        constexpr std::array<core::log_level, 6> LEVELS = {
            core::log_level::TRACE,
            core::log_level::DEBUG,
            core::log_level::INFO,
            core::log_level::WARN,
            core::log_level::ERR,
            core::log_level::FATAL,
        };
        constexpr std::array<std::string_view, LEVELS.size()> LEVEL_NAMES = {
            "Trace", "Debug", "Info", "Warning", "Error", "Fatal",
        };

        [[nodiscard]] u32 level_bit(core::log_level level) noexcept {
            return level < core::log_level::OFF ? 1u << static_cast<u32>(level) : 0u;
        }

        /// <summary>
        /// A field of 'height' across 'area', centred in it.
        /// </summary>
        [[nodiscard]] kit::rect console_panel_centred_field(const kit::rect &area, f32 height) noexcept {
            return kit::rect::at(
              math::vec2(area.min.x, kit::centre_in(area.min.y, area.height(), height)),
              math::vec2(std::max(0.0f, area.width()), height)
            );
        }
    }

    /// <summary>
    /// Only the latest member of a group occupies rows: its headline and, when open, each occurrence. Index these
    /// row counts by sequence number modulo a power of two at least as large as the ring. A repeat moves its weight
    /// from the old slot to the new one. Subtree sums find a clipped row without sorting groups or scanning hidden
    /// lines on a busy frame. The ring lets go in order, so two live lines never share a slot.
    /// </summary>
    struct console_panel::groups {
        struct hash {
            [[nodiscard]] usize operator()(const console_record &record) const noexcept {
                const std::hash<std::string_view> digest = {};
                return (digest(record.category) * 31u + digest(record.text)) * 7u + static_cast<usize>(record.level);
            }
        };

        struct equal {
            [[nodiscard]] bool operator()(const console_record &a, const console_record &b) const noexcept {
                return a.level == b.level && a.category == b.category && a.text == b.text;
            }
        };

        struct group {
            const console_record *key = nullptr;
            std::vector<u64> members = {};
            usize start = 0;
            bool expanded = false;

            [[nodiscard]] usize size() const noexcept {
                return members.size() - start;
            }

            [[nodiscard]] usize rows() const noexcept {
                return expanded && size() > 1 ? size() + 1 : 1;
            }
        };

        struct row {
            u64 seq = 0;
            group *heading = nullptr;
            bool detail = false;
        };

        // The map owns the key bytes. Its addresses, unlike iterators, survive a rehash.
        std::unordered_map<console_record, group, hash, equal> byMessage = {};
        std::vector<group *> slots = {};
        std::vector<usize> weights = {};   // root 1, leaves starting at slots.size()

        // Hold a sequence, never a map address, across ring eviction and rehashing.
        struct anchor {
            u64 seq = 0;
            usize index = 0;
            bool detail = false;
            u64 followTail = 0;  // Follow the next group, but keep the view still for copies of this one.
        };
        anchor reading = {};
        bool changed = false;

        explicit groups(usize capacity) :
            slots(std::bit_ceil(capacity), nullptr),
            weights(slots.size() * 2, 0) {}

        [[nodiscard]] usize slot(u64 seq) const noexcept {
            return static_cast<usize>(seq) & (slots.size() - 1);
        }

        void set_rows(u64 seq, usize count) {
            changed = true;
            usize node = slots.size() + slot(seq);
            weights[node] = count;
            while (node > 1) {
                node /= 2;
                weights[node] = weights[2 * node] + weights[2 * node + 1];
            }
        }

        void add(const console_record &record) {
            auto [entry, inserted] = byMessage.try_emplace(record);
            group &item = entry->second;
            if (inserted) {
                item.key = &entry->first;
            } else {
                set_rows(item.members.back(), 0);
            }
            item.members.push_back(record.seq);
            slots[slot(record.seq)] = &item;
            set_rows(record.seq, item.rows());
        }

        void expire(u64 seq) {
            group &item = *std::exchange(slots[slot(seq)], nullptr);
            ++item.start;
            if (item.size() == 0) {
                set_rows(seq, 0);
                byMessage.erase(*item.key);
                return;
            }
            if (item.expanded) {
                item.expanded = item.size() > 1;
                set_rows(item.members.back(), item.rows());
            }
            if (item.start >= item.size()) {
                const auto first = item.members.begin() + static_cast<std::ptrdiff_t>(item.start);
                std::vector<u64>(first, item.members.end()).swap(item.members);
                item.start = 0;
            }
        }

        // The rows before the oldest slot in storage are the newest rows after a wrap.
        [[nodiscard]] usize offset(u64 oldest) const noexcept {
            usize before = 0;
            for (usize node = slots.size() + slot(oldest); node > 1; node /= 2) {
                if (node % 2 != 0) {
                    before += weights[node - 1];
                }
            }
            return before;
        }

        // Invert at() for just the top row. The group moves as a unit, and newer occurrences enter above
        // the one being read. The sequence is still in its slot if it has not left the ring.
        [[nodiscard]] std::optional<isize> shift(u64 oldest, usize before, u64 newest) const {
            if (!changed || reading.seq == 0 || reading.seq < oldest) {
                return std::nullopt;
            }
            // If the anchor survived, the tail shown with it is also still in the ring.
            if (reading.followTail != 0 && slots[slot(reading.followTail)] != slots[slot(newest)]) {
                return std::nullopt;
            }
            const group &item = *slots[slot(reading.seq)];
            const usize total = weights[1];
            // Track an open group as its occurrences move. A closed message that repeats leaves
            // a zero-weight slot behind. Its prefix now puts the next message in the vacated space.
            const u64 anchorSeq = reading.detail || item.expanded ? item.members.back() : reading.seq;
            usize index = (offset(anchorSeq) + total - before) % total;
            if (reading.detail && item.expanded) {
                const auto first = item.members.begin() + static_cast<isize>(item.start);
                const auto found = std::lower_bound(first, item.members.end(), reading.seq);
                index += static_cast<usize>(item.members.end() - found);
            }
            return static_cast<isize>(index) - static_cast<isize>(reading.index);
        }

        [[nodiscard]] row at(usize index) const {
            index %= weights[1];
            usize node = 1;
            while (node < slots.size()) {
                node *= 2;
                if (index >= weights[node]) {
                    index -= weights[node];
                    ++node;
                }
            }
            group &item = *slots[node - slots.size()];
            if (index == 0) {
                return {.seq = item.members.back(), .heading = &item};
            }
            return {.seq = item.members[item.members.size() - index], .detail = true};
        }
    };

    core::log_level console_panel::min_level() const noexcept {
        for (const auto level : LEVELS) {
            if ((mLevels & level_bit(level)) != 0) {
                return level;
            }
        }
        return core::log_level::OFF;
    }

    void console_panel::set_min_level(core::log_level level) noexcept {
        mLevelOverride = true;
        mLevels = 0;
        for (const auto candidate : LEVELS) {
            if (candidate >= level) {
                mLevels |= level_bit(candidate);
            }
        }
    }

    console_panel::console_panel() :
        editor_panel("Console") {}

    console_panel::~console_panel() = default;

    void console_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        shell.set_flush(true);
        const u64 warnings = context.console().warning_count();
        if (warnings == 0) {
            return;
        }
        // A fixed buffer: the badge is published every frame and allocates nothing.
        std::array<char, 24> digits = {};
        const std::to_chars_result written = std::to_chars(digits.data(), digits.data() + digits.size(), warnings);
        const std::string_view count(digits.data(), static_cast<usize>(written.ptr - digits.data()));
        shell.set_badge(count, kit::tone::PLAY);
    }

    void console_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mLinesDrawn = 0;
        draw_strip(context);
        const console_buffer &console = context.console();
        refresh_matches(console);
        if (!shell.begin_content()) {
            return;
        }
        // Each line with the time it was logged at, in the time column (12 cells); Auto-scroll keeps the list at its
        // newest line while it is there. The time, level and category columns drag wider or narrower (#327).
        const bool grouped = mGroups != nullptr && lines_listed() > 0;
        const usize offset = grouped ? mGroups->offset(mMatches[mMatchStart]) : 0;
        const kit::list_view_props props = {
          .rows = mGroups == nullptr ? lines_listed() : mGroups->weights[1],
          .look = kit::list_look::LOG,
          .follow = mAutoScroll,
          .showTime = true,
          .resizable = true,
          .persistScope = "log:console",
          .rowShift = grouped ? mGroups->shift(mMatches[mMatchStart], offset, mNewestSeqShown) : std::nullopt,
        };
        groups::anchor top = {};
        groups::group *toggle = nullptr;
        kit::list_view lines(LINES_KEY, props);
        const usize firstVisible = lines.first_visible();
        while (lines.step()) {
            for (usize index = lines.first(); index < lines.last(); ++index) {
                const groups::row row = mGroups == nullptr ?
                  groups::row{.seq = mMatches[mMatchStart + index]} : mGroups->at(index + offset);
                if (top.seq == 0 && index >= firstVisible) {
                    top = {row.seq, index, row.detail};
                }
                usize timeLength = 0;
                if (console.read_one(row.seq, mLine)) {
                    // Into a buffer the panel keeps: a steady frame allocates nothing.
                    timeLength = core::format_log_time(mLine.time, mTimeText);
                } else {
                    // Let go by the ring since the frame began (another thread's push): an empty line this frame,
                    // gone from the list in the next.
                    mLine.category.clear();
                    mLine.text.clear();
                    mLine.level = core::log_level::INFO;
                }
                const usize count = row.heading != nullptr ? row.heading->size() : 0;
                const kit::log_line line = {
                  .time = std::string_view(mTimeText.data(), timeLength),
                  .category = mLine.category,
                  .message = mLine.text,
                  .level = mLine.level,
                  .pressable = count > 1,
                  // Keep a press with its group even as more copies arrive under a held pointer.
                  .sequence = row.heading != nullptr ? row.heading->key->seq : row.seq,
                  .occurrences = count,
                  .expanded = count > 1 && row.heading->expanded,
                  .occurrence = row.detail,
                };
                if (lines.line(index, line)) {
                    toggle = row.heading;
                }
                ++mLinesDrawn;
            }
        }
        if (grouped) {
            // The latest copy of an open tail is at its head. Following the bottom would chase its oldest copy.
            const bool openTail = mGroups->slots[mGroups->slot(mNewestSeqShown)]->expanded;
            const bool expanding = toggle != nullptr && !toggle->expanded;
            const bool follow = mAutoScroll && lines.at_bottom() && !expanding;
            if (follow && openTail) {
                top.followTail = mNewestSeqShown;
            }
            mGroups->reading = follow && !openTail ? groups::anchor{} : top;
            mGroups->changed = false;
        }
        // Keep the list's indices stable through the last clipped row of this frame.
        if (toggle != nullptr) {
            toggle->expanded = !toggle->expanded;
            mGroups->set_rows(toggle->members.back(), toggle->rows());
        }
    }

    void console_panel::draw_strip(editor_context &context) {
        kit::toolbar_strip strip(CONSOLE_PANEL_STRIP_KEY, kit::strip_size::TOOL);
        const kit::token_set &tokens = kit::require_kit().tokens();

        if (!mLevelOverride) {
            mLevels = context.user_settings().consoleLevels;
        }
        mGrouped = context.user_settings().groupDuplicates;
        const kit::dropdown_props level = {
          .label = "Levels",
          .height = kit::control_height::SMALL,
          .open = kit::is_popup_open(LEVEL_LIST_KEY),
        };
        if (kit::dropdown(LEVEL_KEY, level)) {
            kit::open_popup(LEVEL_LIST_KEY);
        }
        {
            const kit::popup_menu menu(LEVEL_LIST_KEY);
            if (menu.open()) {
                for (usize index = 0; index < LEVELS.size(); ++index) {
                    const u32 bit = level_bit(LEVELS[index]);
                    const kit::checkbox_props props = {
                      .label = LEVEL_NAMES[index],
                      .checked = (mLevels & bit) != 0,
                      .labelColour = kit::colours_of(LEVELS[index]).level,
                      .menuRow = true,
                    };
                    if (kit::checkbox(LEVEL_NAMES[index], props)) {
                        mLevels ^= bit;
                        mLevelOverride = false;
                        context.user_settings().consoleLevels = mLevels;
                        save_choice(context, bit);
                    }
                }
            }
        }

        // The category filter takes the room the other items leave; a line is listed when its category contains the
        // text, whatever its letter case, as in the search boxes. Applied as it is typed (a live field).
        const kit::rect room = strip.spacer();
        const kit::text_field_props field = {
          .placeholder = "Filter by category",
          .height = kit::field_height::SMALL,
          .live = true,
        };
        (void) kit::text_field(
          CATEGORY_KEY,
          mCategoryFilter,
          field,
          console_panel_centred_field(room, tokens.px(kit::metric::ROW))
        );

        if (kit::checkbox(GROUP_KEY, {.label = "Group duplicates", .checked = mGrouped})) {
            mGrouped = !mGrouped;
            context.user_settings().groupDuplicates = mGrouped;
            save_choice(context, 0);
        }
        if (kit::checkbox(FOLLOW_KEY, {.label = "Auto-scroll", .checked = mAutoScroll})) {
            mAutoScroll = !mAutoScroll;
        }
        (void) kit::tooltip("Keeps the list at its newest line while it is there");
        if (kit::button(CLEAR_KEY, {.label = "Clear", .height = kit::control_height::SMALL})) {
            support::fire_command(context, "console.clear", core::json::document::object());
        }
    }

    void console_panel::save_choice(editor_context &context, u32 levelBit) {
        if (!context.keeps_column_widths()) {
            return;
        }
        const auto &folder = context.user_config_directory();
        const auto saved = update_user_settings(folder, [this, levelBit](editor_user_settings &settings) {
            if (levelBit == 0) {
                settings.groupDuplicates = mGrouped;
            } else {
                settings.consoleLevels = (settings.consoleLevels & ~levelBit) | (mLevels & levelBit);
            }
        });
        if (!saved.has_value() && !folder.empty() && !std::exchange(mSaveWarned, true)) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text("Couldn't save Console preferences.", saved.get_error().message())
            );
        }
    }

    void console_panel::refresh_matches(const console_buffer &console) {
        if (!mMatchesKnown || mMatchedLevels != mLevels || mMatchedGrouped != mGrouped ||
            mMatched.category != mCategoryFilter) {
            mMatched.minLevel = min_level();
            mMatchedLevels = mLevels;
            mMatchedGrouped = mGrouped;
            mMatched.category.assign(mCategoryFilter);
            mMatched.categoryPart = true;
            mMatches.clear();
            mGroups.reset();
            mMatchStart = 0;
            mMatchedThrough = 0;
            mMatchesKnown = true;
        }
        mMatched.sinceSeq = mMatchedThrough;
        const usize previous = mMatches.size();
        mMatchedThrough = console.match(mMatched, mMatches);
        // Take the first live number after matching. A writer may have wrapped the ring during the match.
        const u64 first = console.first_seq();
        while (mMatchStart < previous && mMatches[mMatchStart] < first) {
            if (mGroups != nullptr) {
                mGroups->expire(mMatches[mMatchStart]);
            }
            ++mMatchStart;
        }
        // Keep only the newly arrived lines whose individual level is ticked. Read one at a time, so grouping and
        // allocation stay outside the ring lock and records a writer has already overwritten just drop out.
        usize kept = previous;
        for (usize index = previous; index < mMatches.size(); ++index) {
            const u64 seq = mMatches[index];
            if (seq < first || !console.read_one(seq, mLine) || (mLevels & level_bit(mLine.level)) == 0) {
                continue;
            }
            mMatches[kept++] = seq;
            if (mGrouped) {
                if (mGroups == nullptr) {
                    mGroups = std::make_unique<groups>(console.entry_capacity());
                }
                mGroups->add(mLine);
            }
        }
        mMatches.resize(kept);
        if (mMatchStart > 0 && mMatchStart * 2 >= mMatches.size()) {
            mMatches.erase(mMatches.begin(), mMatches.begin() + static_cast<std::ptrdiff_t>(mMatchStart));
            mMatchStart = 0;
        }
        mNewestSeqShown = mMatches.size() > mMatchStart ? mMatches.back() : 0;
    }
}
