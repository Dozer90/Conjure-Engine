#include "editor/ui/copy_name_menu.h"

#include "conjure/editor/kit/kit.h"

namespace conjure::editor::ui {

    void draw_copy_name_menu(bool requested, std::string_view item, std::string_view name) {
        if (requested) {
            kit::open_popup(COPY_NAME_MENU_KEY);
        }
        const kit::context_menu menu(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
        if (menu.open()) {
            copy_name_item(item, name);
        }
    }

    bool draw_field_menu(bool requested, std::string_view name, const property_field_marks &marks) {
        if (requested) {
            kit::open_popup(COPY_NAME_MENU_KEY);
        }
        const kit::context_menu menu(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
        if (!menu.open()) {
            return false;
        }
        copy_name_item(COPY_FIELD_NAME_ITEM, name);
        if (!marks.marks.pinnable) {
            return false;
        }
        const bool covered = marks.marks.pin == kit::pin_state::COVERED;
        const bool pinned = covered || marks.marks.pin == kit::pin_state::PINNED;
        const std::string_view pins = marks.pinItem.empty() ? PIN_VALUE_ITEM : marks.pinItem;
        const std::string_view item = pinned ? UNPIN_VALUE_ITEM : pins;
        const bool chosen = kit::menu_item(item, {.label = item, .shortcut = "Alt+click", .enabled = !covered});
        if (covered) {
            (void) kit::tooltip(marks.pinLabel);
        }
        return chosen;
    }

    void copy_name_item(std::string_view item, std::string_view name) {
        if (kit::menu_item(item, {.label = item})) {
            kit::set_clipboard_text(name);
        }
    }
}
