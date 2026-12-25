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

    void copy_name_item(std::string_view item, std::string_view name) {
        if (kit::menu_item(item, {.label = item})) {
            kit::set_clipboard_text(name);
        }
    }
}
