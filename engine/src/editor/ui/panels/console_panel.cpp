#include "conjure/editor/ui/panels/console_panel.h"

#include "editor/core/message_target.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/console_buffer.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/platform/key.h"
#include "conjure/platform/motion.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view CONSOLE_PANEL_STRIP_KEY = "tools";
        constexpr std::string_view CONSOLE_PANEL_SEARCH_BAR_KEY = "search_bar";

        // The search over the strip: how long it takes to slide open or shut, the category field's width, and the
        // least each field keeps in a narrow panel (a category narrower than that is left out). Pixels at 100 %.
        constexpr f32 CONSOLE_PANEL_SLIDE_SECONDS = 0.15f;
        constexpr f32 CONSOLE_PANEL_CATEGORY_WIDTH = 110.0f;
        constexpr f32 CONSOLE_PANEL_LEAST_MESSAGE = 80.0f;
        constexpr f32 CONSOLE_PANEL_LEAST_CATEGORY = 24.0f;
        constexpr f32 CONSOLE_PANEL_WIDE_MESSAGE = 200.0f;
        constexpr f32 CONSOLE_PANEL_REOPEN_MARGIN = 24.0f;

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

        struct console_panel_search_parts {
            kit::rect message = {};
            std::optional<kit::rect> category = std::nullopt;
            std::optional<kit::rect> clear = std::nullopt;
        };

        /// <summary>
        /// Places the search across 'bar': the clear button at its right end, the category field beside it, and the
        /// message field over the rest. The message field gives way first, down to its least, then the category field.
        /// The bar that is still sliding is a narrow one, so it needs no layout of its own.
        /// </summary>
        [[nodiscard]] console_panel_search_parts console_panel_arrange_search(
          const kit::rect &bar,
          const kit::token_set &tokens,
          bool wide,
          bool categoryActive
        ) {
            const f32 gap = tokens.px(kit::metric::GAP_HEADER);
            const f32 least = kit::view_px(CONSOLE_PANEL_LEAST_MESSAGE, tokens);
            const f32 height = tokens.px(kit::metric::ROW);
            const math::vec2 button = kit::size_of(kit::icon_button_size::HEADER, tokens);
            const auto field = [&bar, height](f32 left, f32 right) {
                const kit::rect area = {math::vec2(left, bar.min.y), math::vec2(right, bar.max.y)};
                return console_panel_centred_field(area, height);
            };
            console_panel_search_parts parts = {};
            f32 end = bar.max.x;
            // When Category disappears, the cross is the only way to clear its filter.
            if (!wide && (categoryActive || bar.width() >= least + gap + button.x)) {
                const f32 top = kit::centre_in(bar.min.y, bar.height(), button.y);
                parts.clear = kit::rect::at(math::vec2(end - button.x, top), button);
                end -= button.x + gap;
            }
            const f32 room = end - bar.min.x - gap - least;
            const f32 category = std::min(kit::view_px(CONSOLE_PANEL_CATEGORY_WIDTH, tokens), room);
            if (category >= kit::view_px(CONSOLE_PANEL_LEAST_CATEGORY, tokens)) {
                parts.category = field(end - category, end);
                end -= category + gap;
            }
            parts.message = field(bar.min.x, end);
            return parts;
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
            std::string foldedText = {};
            std::string foldedCategory = {};
            std::vector<u64> members = {};
            usize start = 0;
            bool expanded = false;
            bool included = false;

            [[nodiscard]] usize size() const noexcept {
                return members.size() - start;
            }

            [[nodiscard]] usize rows() const noexcept {
                return expanded && size() > 1 ? size() + 1 : 1;
            }
        };

        // One comparison per distinct line, even when repeats are shown separately. An invalid query could match
        // in the middle of a UTF-8 code point in a byte search. Keep the code-point comparison for that case.
        struct filter {
            std::string text = {};
            std::string category = {};
            u32 levels = 0;
            bool valid = true;

            void prepare(std::string &part, std::string_view input) const {
                part.assign(input);
                if (!valid) {
                    return;
                }
                if (std::all_of(input.begin(), input.end(), [](char byte) { return static_cast<u8>(byte) < 128; })) {
                    core::str::to_lower_in_place(part);
                } else {
                    part = core::str::fold_case_unicode(input);
                }
            }

            [[nodiscard]] bool includes(const group &item) const {
                const console_record &line = *item.key;
                if ((levels & level_bit(line.level)) == 0) {
                    return false;
                }
                if (!valid) {
                    return core::str::icontains_unicode(line.category, category) &&
                      core::str::icontains_unicode(line.text, text);
                }
                return core::str::contains(item.foldedCategory, category) && core::str::contains(item.foldedText, text);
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
        filter query = {};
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

        [[nodiscard]] bool add(const console_record &record) {
            auto [entry, inserted] = byMessage.try_emplace(record);
            group &item = entry->second;
            if (inserted) {
                item.key = &entry->first;
                item.foldedText = core::str::fold_case_unicode(record.text);
                item.foldedCategory = core::str::fold_case_unicode(record.category);
                item.included = query.includes(item);
            } else if (item.included) {
                set_rows(item.members.back(), 0);
            }
            item.members.push_back(record.seq);
            slots[slot(record.seq)] = &item;
            if (item.included) {
                set_rows(record.seq, item.rows());
            }
            return item.included;
        }

        void refilter(u32 levels, std::string_view text, std::string_view category) {
            query.levels = levels;
            query.valid = core::str::is_valid_utf8(text) && core::str::is_valid_utf8(category);
            query.prepare(query.text, text);
            query.prepare(query.category, category);
            // A changed filter starts with collapsed groups and no reading anchor. Rebuild the row sums upwards
            // once instead of walking to the root and back for each of 65,536 records.
            reading = {};
            changed = false;
            for (auto &entry : byMessage) {
                group &item = entry.second;
                item.expanded = false;
                item.included = query.includes(item);
                weights[slots.size() + slot(item.members.back())] = item.included ? 1u : 0u;
            }
            for (usize node = slots.size() - 1; node > 0; --node) {
                weights[node] = weights[2 * node] + weights[2 * node + 1];
            }
        }

        void expire(u64 seq) {
            group *expired = std::exchange(slots[slot(seq)], nullptr);
            if (expired == nullptr) {
                return;  // The writer overtook the reader before it could take this record.
            }
            group &item = *expired;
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
        if (lines_listed() == 0 && (!mMessageFilter.empty() || !mCategoryFilter.empty())) {
            // No action here: the clear button stands above, in the search.
            (void) kit::empty_state(NO_MATCH_KEY, {.icon = "search", .text = "No matching messages"});
            return;
        }
        // Each line with the time it was logged at, in the time column (12 cells); Auto-scroll keeps the list at its
        // newest line while it is there. The time, level and category columns drag wider or narrower (#327).
        const bool grouped = mGrouped && lines_listed() > 0;
        const usize offset = grouped ? mGroups->offset(mMatches[mMatchStart]) : 0;
        const kit::list_view_props props = {
          .rows = grouped ? mGroups->weights[1] : lines_listed(),
          .look = kit::list_look::LOG,
          .follow = mAutoScroll,
          .showTime = true,
          .resizable = true,
          .persistScope = "log:console",
          .rowShift = grouped ? mGroups->shift(mMatches[mMatchStart], offset, mNewestSeqShown) : std::nullopt,
        };
        if (mSelected.sequence != 0 && !kit::text_input_active() &&
            kit::shortcut(platform::key::C, platform::key_modifier_flags::CONTROL)) {
            kit::set_clipboard_text(mSelectedText);
        }
        groups::anchor top = {};
        groups::group *toggle = nullptr;
        kit::list_view lines(LINES_KEY, props);
        const usize firstVisible = lines.first_visible();
        while (lines.step()) {
            for (usize index = lines.first(); index < lines.last(); ++index) {
                const groups::row row = grouped ?
                  mGroups->at(index + offset) : groups::row{.seq = mMatches[mMatchStart + index]};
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
                // Keep a press with its group even as more copies arrive under a held pointer.
                const row_id id = {row.heading != nullptr ? row.heading->key->seq : row.seq, row.detail};
                const bool selected = id == mSelected;
                const kit::log_line line = {
                  .time = std::string_view(mTimeText.data(), timeLength),
                  .category = mLine.category,
                  .message = mLine.text,
                  .level = mLine.level,
                  .pressable = true,
                  .sequence = id.sequence,
                  .occurrences = count,
                  .expanded = count > 1 && row.heading->expanded,
                  .occurrence = row.detail,
                  .selected = selected,
                  .note = selected ? mNote : std::string_view(),
                };
                const bool pressed = lines.line(index, line);
                if (pressed) {
                    mSelected = id;
                    mSelectedText = mLine.text;
                    mNote = {};
                }
                // The second click of a double click takes back what the first did to a group.
                const bool activated = lines.line_activated() && selected;
                if (count > 1 && (pressed || activated)) {
                    toggle = row.heading;
                }
                if (activated) {
                    follow_line(context);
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

        if (!mLevelOverride) {
            mLevels = context.user_settings().consoleLevels;
        }
        mGrouped = context.user_settings().groupDuplicates;
        const kit::dropdown_props level = {
          .label = "Levels",
          .height = kit::control_height::SMALL,
          .open = kit::is_popup_open(LEVEL_LIST_KEY),
        };
        kit::kit_context &kit = kit::require_kit();
        const auto &tokens = kit.tokens();
        // Keep Levels until there is no room even for Levels and the cross alone.
        const f32 space = strip.bounds().max.x - tokens.px(kit::metric::PAD_CONTROL) - strip.next_start();
        const bool showLevels = mCategoryFilter.empty() ||
          kit::measure(level, kit.metrics(), tokens).x + tokens.px(kit::metric::GAP_HEADER) +
            kit::size_of(kit::icon_button_size::HEADER, tokens).x <= space;
        if (showLevels && kit::dropdown(LEVEL_KEY, level)) {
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

        // Reserve the measured controls before laying out the search. A spacer would use the previous frame's
        // widths, so the controls would jump for one frame each time the layout changed.
        const kit::checkbox_props group = {.label = "Group duplicates", .checked = mGrouped};
        const kit::checkbox_props follow = {.label = "Auto-scroll", .checked = mAutoScroll};
        const kit::button_props clear = {.label = "Clear", .height = kit::control_height::SMALL};
        const math::vec2 groupSize = kit::measure(group, kit.metrics(), kit.tokens());
        const math::vec2 followSize = kit::measure(follow, kit.metrics(), kit.tokens());
        const math::vec2 clearSize = kit::measure(clear, kit.metrics(), kit.tokens());
        const f32 covered = draw_search(strip, groupSize.x + followSize.x + clearSize.x);
        // Submit nothing hidden under the narrow overlay. During the slide clip partly covered controls too.
        std::optional<kit::clip_scope> uncovered = std::nullopt;
        if (covered > strip.bounds().min.x && covered < strip.bounds().max.x) {
            const kit::rect right = {math::vec2(covered, strip.bounds().min.y), strip.bounds().max};
            uncovered.emplace(kit::painter::window(), right);
        }

        const kit::rect groupArea = strip.place(groupSize);
        if (groupArea.max.x > covered && kit::checkbox(GROUP_KEY, group, groupArea)) {
            mGrouped = !mGrouped;
            context.user_settings().groupDuplicates = mGrouped;
            save_choice(context, 0);
        }
        const kit::rect followArea = strip.place(followSize);
        if (followArea.max.x > covered) {
            if (kit::checkbox(FOLLOW_KEY, follow, followArea)) {
                mAutoScroll = !mAutoScroll;
            }
            (void) kit::tooltip("Keeps the list at its newest line while it is there");
        }
        const kit::rect clearArea = strip.place(clearSize);
        if (clearArea.max.x > covered && kit::button(CLEAR_KEY, clear, clearArea)) {
            support::fire_command(context, "console.clear", core::json::document::object());
        }
    }

    f32 console_panel::draw_search(kit::toolbar_strip &strip, f32 controlsWidth) {
        kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const kit::rect &room = strip.bounds();
        const kit::icon_button_props button = {
          .icon = "search",
          .label = "Search messages",
          .size = kit::icon_button_size::SMALL,
          .iconSize = kit::metric::ICON,
        };
        const f32 gap = tokens.px(kit::metric::GAP_HEADER);
        const f32 right = room.max.x - tokens.px(kit::metric::PAD_CONTROL);
        const f32 available = right - strip.next_start();
        // Count the gaps before Group duplicates, Auto-scroll and Clear. Within the remaining bar the message
        // shares one gap with Category. Once narrow, wait for some spare room before showing both fields again.
        const f32 barWidth = available - controlsWidth - 3.0f * gap;
        const f32 messageWidth = barWidth - gap - kit::view_px(CONSOLE_PANEL_CATEGORY_WIDTH, tokens);
        const f32 margin = mWide ? 0.0f : kit::view_px(CONSOLE_PANEL_REOPEN_MARGIN, tokens);
        mWide = messageWidth >= kit::view_px(CONSOLE_PANEL_WIDE_MESSAGE, tokens) + margin;
        const kit::rect place = mWide ? strip.slot(barWidth) : strip.place(kit::measure(button, kit.metrics(), tokens));
        if (!mWide) {
            (void) strip.slot(barWidth - place.width() - gap);
        }

        // Claimed every frame: a route is honoured from the frame after it is claimed.
        const bool asked = kit::shortcut(platform::key::F, platform::key_modifier_flags::CONTROL);
        if (asked || !mMessageFilter.empty() || !mCategoryFilter.empty()) {
            open_search(true);
        }
        const bool takeFocus = std::exchange(mFocusSearch, false) || asked;
        const f32 step = kit::frame_seconds() / CONSOLE_PANEL_SLIDE_SECONDS;
        if (!mWide) {
            mSearchShown = math::saturate(mSearchShown + (mSearchOpen ? step : -step));
        }
        if (!mWide && !mSearchOpen && mSearchShown <= 0.0f) {
            // The fields take the button's place in the next frame, once this press is over.
            if (kit::icon_button(SEARCH_KEY, button, place)) {
                mFocusSearch = true;
                open_search(true);
            }
            (void) kit::tooltip(button.label);
            return room.min.x;
        }

        const f32 widest = std::max(0.0f, available);
        const f32 narrowest = std::min(widest, kit::view_px(CONSOLE_PANEL_LEAST_MESSAGE, tokens));
        const f32 eased = math::smoothstep(0.0f, 1.0f, mSearchShown);
        const f32 width = mWide ? barWidth : std::round(math::lerp(narrowest, widest, eased));
        const kit::rect bar = {
          math::vec2(place.min.x, room.min.y),
          math::vec2(place.min.x + width, room.max.y)
        };
        const console_panel_search_parts parts = console_panel_arrange_search(
          bar, tokens, mWide, !mCategoryFilter.empty()
        );
        // Both fields narrow the list as they are typed in (live), whatever the letter case.
        const kit::search_field_props message = {
          .placeholder = "Search messages",
          .height = kit::field_height::SMALL,
          .takeFocus = takeFocus,
          .live = true,
        };
        if (mWide && !mMessageFilter.empty()) {
            // Take the press before the field, then paint over its frame. Neither text nor caret can run under X.
            const f32 inset = tokens.px(kit::metric::LINE_WIDTH);
            const f32 side = parts.message.height() - 2.0f * inset;
            const math::vec2 corner(parts.message.max.x - inset - side, parts.message.min.y + inset);
            kit::widget_scope cross(CLEAR_MESSAGE_KEY, kit::rect::at(corner, math::vec2(side)),
              kit::detail::options_of(kit::widget_kind::ICON_BUTTON));
            kit::detail::pointer_cursor(cross);
            (void) kit::tooltip("Clear search");
            (void) kit::detail::search_with_tail(MESSAGE_KEY, mMessageFilter, message, parts.message, side + inset);
            const kit::icon_button_props clear = {
              .icon = "window.close", .label = "Clear search", .size = kit::icon_button_size::HEADER,
              .iconSize = kit::metric::ICON_SMALL, .iconColour = kit::colour_token::MUTED,
            };
            if (kit::draw(cross, clear)) {
                mMessageFilter.clear();
            }
        } else if (mCategoryFilter.empty() || parts.message.width() >= tokens.px(kit::metric::ROW)) {
            (void) kit::search_field(MESSAGE_KEY, mMessageFilter, message, parts.message);
        }
        if (parts.category.has_value()) {
            const kit::text_field_props category = {
              .placeholder = "Category",
              .height = kit::field_height::SMALL,
              .live = true,
            };
            (void) kit::text_field(CATEGORY_KEY, mCategoryFilter, category, *parts.category);
        }
        if (parts.clear.has_value()) {
            const kit::icon_button_props clear = {
              .icon = "window.close",
              .label = "Clear search",
              .size = kit::icon_button_size::HEADER,
              .iconSize = kit::metric::ICON_SMALL,
            };
            if (kit::icon_button(CLEAR_SEARCH_KEY, clear, *parts.clear)) {
                mMessageFilter.clear();
                mCategoryFilter.clear();
            }
            (void) kit::tooltip(clear.label);
        }
        if (!mWide) {
            // Takes the pointer between the fields too, before the items below are submitted.
            const kit::widget_options cover = {
              .kind = kit::widget_kind::CONTAINER,
              .interactive = false,
              .focusable = false,
            };
            const kit::widget_scope behind(CONSOLE_PANEL_SEARCH_BAR_KEY, bar, cover);
        }

        // Asked once both fields were drawn: a click from one into the other ends the first edit and starts the second
        // in this same frame, whichever is drawn first. The keyboard's focus ring (Tab goes to a field without typing
        // in it) keeps the search open but never opens it again. ImGui leaves the ring on a field after Escape or a
        // click elsewhere, which both end the search.
        const kit::edit_session &edits = kit.edits();
        const u32 messageId = kit::field_id(MESSAGE_KEY);
        const u32 categoryId = parts.category.has_value() ? kit::field_id(CATEGORY_KEY) : 0;
        const bool typing = edits.owns(messageId) || edits.owns(categoryId);
        const bool left = kit::mouse_clicked(kit::mouse_button::LEFT) || kit::key_pressed(platform::key::ESCAPE);
        const bool ringed = (mWide || mSearchOpen) && !left &&
          (kit::detail::has_keyboard_focus(messageId) || kit::detail::has_keyboard_focus(categoryId));
        open_search(typing || ringed || !mMessageFilter.empty() || !mCategoryFilter.empty());
        if (mWide) {
            // Shrinking with a live edit must keep the same field and caret, including in Category, on frame one.
            mSearchShown = mSearchOpen ? 1.0f : 0.0f;
            return room.min.x;
        }
        return mSearchShown >= 1.0f ? std::numeric_limits<f32>::max() : bar.max.x + tokens.px(kit::metric::GAP_HEADER);
    }

    void console_panel::open_search(bool open) {
        if (std::exchange(mSearchOpen, open) != open && platform::reduced_motion()) {
            mSearchShown = open ? 1.0f : 0.0f;
        }
    }

    void console_panel::save_choice(editor_context &context, u32 levelBit) {
        if (context.viewed_prefab() || !context.keeps_column_widths()) {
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

    void console_panel::follow_line(editor_context &context) {
        message_target target = find_message_target(context, mLine.text, mLine.subject);
        mNote = target.missing;
        if (target.path.empty() && context.viewed_prefab() != nullptr) {
            // An open prefab covers the scene, and its own objects are not the scene's.
            mNote = target.found() ? "Choose Back to see it" : std::string_view();
            return;
        }
        if (target.found()) {
            mGoal = console_goal{target.object, std::move(target.path)};
        }
    }

    void console_panel::refresh_matches(const console_buffer &console) {
        // A keypress needs only two reads of the ring's bounds. Writers may wrap while the panel takes new
        // lines. Read the oldest bound last, discard anything already lost and skip any further losses below.
        const u64 last = console.last_seq();
        const u64 first = console.first_seq();
        if (first > last) {
            mGroups.reset();
            mMatches.clear();
            mMatchStart = 0;
            mNewestSeqShown = 0;
            mSelected = {};
            return;
        }
        const bool start = mGroups == nullptr;
        if (start) {
            mGroups = std::make_unique<groups>(console.entry_capacity());
            mIndexedThrough = first - 1;
        } else {
            for (u64 seq = mIndexedFirst; seq < first && seq <= mIndexedThrough; ++seq) {
                mGroups->expire(seq);
            }
            while (mMatchStart < mMatches.size() && mMatches[mMatchStart] < first) {
                ++mMatchStart;
            }
        }
        mIndexedFirst = first;

        if (start || mMatchedLevels != mLevels || mMatchedGrouped != mGrouped ||
            mMatchedCategory != mCategoryFilter || mMatchedMessage != mMessageFilter) {
            mMatchedLevels = mLevels;
            mMatchedGrouped = mGrouped;
            mMatchedCategory = mCategoryFilter;
            mMatchedMessage = mMessageFilter;
            mGroups->refilter(mLevels, mMessageFilter, mCategoryFilter);
            mMatches.clear();
            mMatchStart = 0;
            for (u64 seq = first; seq <= mIndexedThrough; ++seq) {
                const groups::group *item = mGroups->slots[mGroups->slot(seq)];
                if (item != nullptr && item->included) {
                    mMatches.push_back(seq);
                }
            }
        }

        // Keep the existing sequence and duplicate index for all lines, including hidden ones. A filter edit
        // never rereads, allocates strings for or rehashes the retained records.
        for (u64 seq = std::max(first, mIndexedThrough + 1); seq <= last; ++seq) {
            if (console.read_one(seq, mLine) && mGroups->add(mLine)) {
                mMatches.push_back(seq);
            }
        }
        mIndexedThrough = last;
        if (mMatchStart > 0 && mMatchStart * 2 >= mMatches.size()) {
            mMatches.erase(mMatches.begin(), mMatches.begin() + static_cast<std::ptrdiff_t>(mMatchStart));
            mMatchStart = 0;
        }
        mNewestSeqShown = mMatches.size() > mMatchStart ? mMatches.back() : 0;
    }
}
