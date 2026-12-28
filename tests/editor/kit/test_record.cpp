#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/record.h"

#include <set>
#include <string>
#include <string_view>

// record.h (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.10): the frame record, without ImGui.

using namespace conjure;
using namespace conjure::editor::kit;

namespace {
    [[nodiscard]] record_item item_of(widget_kind kind, u32 id) {
        record_item item = {};
        item.kind = kind;
        item.id = id;
        item.bounds = rect::at(math::vec2(static_cast<f32>(id), 0.0f), math::vec2(10.0f, 22.0f));
        return item;
    }
}

TEST_SUITE("editor/kit/record") {
    TEST_CASE("widget_kind - every kind has a unique snake-case name") {
        std::set<std::string_view> names = {};
        for (usize index = 0; index < static_cast<usize>(widget_kind::COUNT); ++index) {
            CAPTURE(index);
            const std::string_view name = to_string(static_cast<widget_kind>(index));
            REQUIRE_FALSE(name.empty());
            names.insert(name);
        }
        CHECK(names.size() == static_cast<usize>(widget_kind::COUNT));
        CHECK(to_string(widget_kind::ICON_BUTTON) == "icon_button");
        // The popups' kinds (phase 2): titles and submenu rows, items, list rows and dialogs.
        CHECK(to_string(widget_kind::MENU) == "menu");
        CHECK(to_string(widget_kind::MENU_ITEM) == "menu_item");
        CHECK(to_string(widget_kind::LIST_ROW) == "list_row");
        CHECK(to_string(widget_kind::DIALOG) == "dialog");
        // The data views' kinds (phase 3): tree, table and list rows, a table's header cells, the empty state.
        CHECK(to_string(widget_kind::TREE_ROW) == "tree_row");
        CHECK(to_string(widget_kind::TABLE_HEADER) == "table_header");
        CHECK(to_string(widget_kind::TABLE_ROW) == "table_row");
        CHECK(to_string(widget_kind::LOG_ROW) == "log_row");
        CHECK(to_string(widget_kind::HISTORY_ROW) == "history_row");
        CHECK(to_string(widget_kind::EMPTY_STATE) == "empty_state");
        // The property containers' and overlays' kinds (phase 3): a section's header, a row, a group's row, an overlay
        // card or banner, a picture.
        CHECK(to_string(widget_kind::SECTION) == "section");
        CHECK(to_string(widget_kind::PROPERTY_ROW) == "property_row");
        CHECK(to_string(widget_kind::PROPERTY_GROUP) == "property_group");
        CHECK(to_string(widget_kind::OVERLAY) == "overlay");
        CHECK(to_string(widget_kind::PICTURE) == "picture");
        // Phase 4's: a grid's tile, a progress bar, a sparkline, a colour picker and its surfaces, a gradient stop
        // editor and its stops.
        CHECK(to_string(widget_kind::GRID_TILE) == "grid_tile");
        CHECK(to_string(widget_kind::PROGRESS) == "progress");
        CHECK(to_string(widget_kind::SPARKLINE) == "sparkline");
        CHECK(to_string(widget_kind::COLOUR_PICKER) == "colour_picker");
        CHECK(to_string(widget_kind::COLOUR_SLIDER) == "colour_slider");
        CHECK(to_string(widget_kind::GRADIENT) == "gradient");
        CHECK(to_string(widget_kind::GRADIENT_STOP) == "gradient_stop");
        CHECK(to_string(widget_kind::NAV_ROW) == "nav_row");
        CHECK(to_string(widget_kind::CHOICE_CARD) == "choice_card");
        CHECK(to_string(widget_kind::COUNT).empty());
    }

    TEST_CASE("frame_record - records items with their keys in submission order") {
        frame_record record;
        record.begin_frame(7);
        CHECK(record.frame() == 7);
        CHECK(record.items().empty());
        const u32 first = record.add(item_of(widget_kind::BUTTON, 11), "regenerate");
        const u32 second = record.add(item_of(widget_kind::CHECKBOX, 12), "grid");
        CHECK(first == 0);
        CHECK(second == 1);
        REQUIRE(record.items().size() == 2);
        CHECK(record.key_of(record.items()[0]) == "regenerate");
        CHECK(record.key_of(record.items()[1]) == "grid");
        CHECK(record.text_of(record.items()[0]).empty());
        CHECK(record.items()[1].bounds.min.x == 12.0f);

        const record_item *found = record.find("grid");
        REQUIRE(found != nullptr);
        CHECK(found->kind == widget_kind::CHECKBOX);
        CHECK(record.find("missing") == nullptr);
        CHECK(record.find_id(11) == &record.items()[0]);
        CHECK(record.find_id(99) == nullptr);
        CHECK(record.find_id(0) == nullptr);
        CHECK(record.count(widget_kind::BUTTON) == 1);
        CHECK(record.count(widget_kind::TOGGLE) == 0);
    }

    TEST_CASE("frame_record - texts join with one space, even when another item recorded text in between") {
        frame_record record;
        record.begin_frame(1);
        const u32 snap = record.add(item_of(widget_kind::BUTTON, 1), "snap");
        record.append_text(snap, "Snap");
        record.append_text(snap, "0.5");
        CHECK(record.text_of(record.items()[snap]) == "Snap 0.5");

        const u32 other = record.add(item_of(widget_kind::LABEL, 2), "state");
        record.append_text(other, "Playing, paused");
        record.append_text(snap, "!");
        CHECK(record.text_of(record.items()[snap]) == "Snap 0.5 !");
        CHECK(record.text_of(record.items()[other]) == "Playing, paused");
        CHECK(record.key_of(record.items()[other]) == "state");

        // Nothing for an empty text, no item or an index past the end.
        record.append_text(other, "");
        record.append_text(NO_RECORD_ITEM, "lost");
        record.append_text(57, "lost");
        CHECK(record.text_of(record.items()[other]) == "Playing, paused");
    }

    TEST_CASE("frame_record - update replaces the state and tokens, keeping key and text") {
        frame_record record;
        record.begin_frame(1);
        const u32 index = record.add(item_of(widget_kind::BUTTON, 5), "play");
        record.append_text(index, "Play");
        record_item latest = item_of(widget_kind::ICON_BUTTON, 5);
        latest.state = item_state_flags::VISIBLE | item_state_flags::HOVERED;
        latest.fill = colour_token::PLAY_SOFT;
        latest.line = colour_token::CLEAR;
        latest.text = colour_token::PLAY_TEXT;
        latest.role = type_role::CONTROL;
        record.update(index, latest);
        record.update(40, latest);
        const record_item &stored = record.items()[index];
        CHECK(stored.kind == widget_kind::ICON_BUTTON);
        CHECK(stored.has(item_state_flags::HOVERED));
        CHECK_FALSE(stored.has(item_state_flags::PRESSED));
        CHECK(stored.fill == colour_token::PLAY_SOFT);
        CHECK(stored.text == colour_token::PLAY_TEXT);
        CHECK(stored.role == type_role::CONTROL);
        CHECK(record.key_of(stored) == "play");
        CHECK(record.text_of(stored) == "Play");
    }

    TEST_CASE("frame_record - disabled, it records nothing") {
        frame_record record;
        record.set_enabled(false);
        CHECK_FALSE(record.enabled());
        record.begin_frame(1);
        CHECK(record.add(item_of(widget_kind::BUTTON, 1), "a") == NO_RECORD_ITEM);
        CHECK(record.items().empty());
        record.set_enabled(true);
        CHECK(record.add(item_of(widget_kind::BUTTON, 1), "a") == 0);
    }

    TEST_CASE("frame_record - a new frame forgets the last one and steady frames allocate nothing") {
        frame_record record;
        const auto one_frame = [&record](u64 frame) {
            record.begin_frame(frame);
            for (u32 index = 0; index < 64; ++index) {
                const u32 added = record.add(item_of(widget_kind::BUTTON, index + 1), "a widget key of some length");
                record.append_text(added, "label");
                record.append_text(added, "detail");
            }
        };
        one_frame(1);
        CHECK(record.items().size() == 64);
        one_frame(2);
        CHECK(record.items().size() == 64);
        CHECK(record.frame() == 2);
        CONJURE_CHECK_NO_ALLOCATIONS(one_frame(3));
        record.begin_frame(4);
        CHECK(record.items().empty());
    }

    TEST_CASE("regression - phase3a frame_record moves an earlier item's text to the end without allocating") {
        // A table row records its cells' texts after a widget in an earlier cell recorded its own: the row's text run
        // moves to the end of the strings. It was copied through a temporary string, which allocated every frame for
        // a run longer than the string's small buffer.
        frame_record record;
        const auto one_frame = [&record](u64 frame) {
            record.begin_frame(frame);
            for (u32 index = 0; index < 16; ++index) {
                const u32 row = record.add(item_of(widget_kind::TABLE_ROW, index * 2 + 1), "row");
                record.append_text(row, "Cell (19) transform.position");
                const u32 unpin = record.add(item_of(widget_kind::ICON_BUTTON, index * 2 + 2), "unpin");
                record.append_text(unpin, "Unpin");
                record.append_text(row, "gizmo drag");
            }
        };
        one_frame(1);
        REQUIRE(record.items().size() == 32);
        CHECK(record.text_of(record.items()[0]) == "Cell (19) transform.position gizmo drag");
        CHECK(record.text_of(record.items()[1]) == "Unpin");
        one_frame(2);
        CONJURE_CHECK_NO_ALLOCATIONS(one_frame(3));
        CHECK(record.text_of(record.items()[30]) == "Cell (19) transform.position gizmo drag");
        CHECK(record.text_of(record.items()[31]) == "Unpin");
    }

    TEST_CASE("frame_record - moves keep the items") {
        frame_record record;
        record.begin_frame(3);
        (void) record.add(item_of(widget_kind::DOT, 1), "dot");
        frame_record moved = std::move(record);
        REQUIRE(moved.items().size() == 1);
        CHECK(moved.key_of(moved.items()[0]) == "dot");
        CHECK(moved.frame() == 3);
    }

    TEST_CASE("record_item - a key or text range past the record reads as empty") {
        frame_record record;
        record.begin_frame(1);
        record_item stray = item_of(widget_kind::LABEL, 1);
        stray.keyOffset = 1000;
        stray.keyLength = 4;
        stray.textOffset = 2000;
        stray.textLength = 1;
        CHECK(record.key_of(stray).empty());
        CHECK(record.text_of(stray).empty());
    }
}
