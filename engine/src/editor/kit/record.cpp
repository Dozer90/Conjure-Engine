#include "conjure/editor/kit/record.h"

#include <array>

// The frame record (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.10).

namespace conjure::editor::kit {

    namespace {
        constexpr std::array<std::string_view, static_cast<usize>(widget_kind::COUNT)> WIDGET_KIND_NAMES = {
            "custom", "button", "icon_button", "toggle", "segmented", "checkbox", "pin_toggle", "badge", "dot", "label",
            "separator", "dropdown", "text_field", "search_field", "number_field", "vector_field", "colour_swatch",
            "asset_slot", "container", "menu", "menu_item", "list_row", "dialog", "tree_row", "table_header",
            "table_row", "log_row", "history_row", "empty_state", "section", "property_row", "property_group",
            "overlay", "picture", "grid_tile", "progress", "sparkline", "colour_picker", "colour_slider",
            "gradient", "gradient_stop", "nav_row", "choice_card",
        };
    }

    std::string_view to_string(widget_kind kind) noexcept {
        const usize index = static_cast<usize>(kind);
        return index < WIDGET_KIND_NAMES.size() ? WIDGET_KIND_NAMES[index] : std::string_view();
    }

    frame_record::frame_record() = default;

    frame_record::~frame_record() = default;

    void frame_record::begin_frame(u64 frame) noexcept {
        mItems.clear();
        mStrings.clear();
        mFrame = frame;
    }

    u32 frame_record::add(const record_item &item, std::string_view key) {
        if (!mEnabled) {
            return NO_RECORD_ITEM;
        }
        record_item stored = item;
        stored.keyOffset = static_cast<u32>(mStrings.size());
        stored.keyLength = static_cast<u32>(key.size());
        mStrings.append(key);
        stored.textOffset = static_cast<u32>(mStrings.size());
        stored.textLength = 0;
        mItems.push_back(stored);
        return static_cast<u32>(mItems.size() - 1);
    }

    void frame_record::append_text(u32 index, std::string_view text, bool whole) {
        if (index >= mItems.size() || text.empty()) {
            return;
        }
        record_item &item = mItems[index];
        item.textWhole = whole && (item.textLength == 0 || item.textWhole);
        const bool atEnd = item.textOffset + item.textLength == mStrings.size();
        if (!atEnd) {
            // Another item recorded text since: this item's text moves to the end so it stays one run. Widgets draw
            // their text while their scope is open, so this happens for a widget that paints after a nested one (a
            // table row's cells after a widget in an earlier cell). The run is copied within the string's own memory,
            // reserved first so the copy's source stays where it is, and a steady frame allocates nothing.
            const usize from = item.textOffset;
            const usize length = item.textLength;
            mStrings.reserve(mStrings.size() + length + 1 + text.size());
            item.textOffset = static_cast<u32>(mStrings.size());
            mStrings.append(mStrings.data() + from, length);
        }
        if (item.textLength > 0) {
            mStrings.push_back(' ');
            ++item.textLength;
        }
        mStrings.append(text);
        item.textLength += static_cast<u32>(text.size());
    }

    void frame_record::update(u32 index, const record_item &item) noexcept {
        if (index >= mItems.size()) {
            return;
        }
        record_item &stored = mItems[index];
        stored.kind = item.kind;
        stored.id = item.id;
        stored.bounds = item.bounds;
        stored.state = item.state;
        stored.fill = item.fill;
        stored.line = item.line;
        stored.text = item.text;
        stored.role = item.role;
    }

    std::string_view frame_record::key_of(const record_item &item) const noexcept {
        if (static_cast<usize>(item.keyOffset) + item.keyLength > mStrings.size()) {
            return {};
        }
        return std::string_view(mStrings).substr(item.keyOffset, item.keyLength);
    }

    std::string_view frame_record::text_of(const record_item &item) const noexcept {
        if (static_cast<usize>(item.textOffset) + item.textLength > mStrings.size()) {
            return {};
        }
        return std::string_view(mStrings).substr(item.textOffset, item.textLength);
    }

    const record_item *frame_record::find(std::string_view key) const noexcept {
        for (const record_item &item : mItems) {
            if (key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    const record_item *frame_record::find_id(u32 id) const noexcept {
        if (id == 0) {
            return nullptr;
        }
        for (const record_item &item : mItems) {
            if (item.id == id) {
                return &item;
            }
        }
        return nullptr;
    }

    usize frame_record::count(widget_kind kind) const noexcept {
        usize total = 0;
        for (const record_item &item : mItems) {
            if (item.kind == kind) {
                ++total;
            }
        }
        return total;
    }
}
