#include "editor/ui/copy_name_menu.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/result.h"

#include <string>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // Whether the clipboard held a value the row takes when its menu opened, in the window's state.
        constexpr std::string_view PASTE_FITS_KEY = "paste_fits";

        /// <summary>
        /// The clipboard's text as a value the field takes; nullopt for a text that is no JSON or does not fit. A field
        /// that takes none does not read the clipboard.
        /// </summary>
        [[nodiscard]] std::optional<core::json::document> clipboard_value(const field_menu &menu) {
            if (!menu.fits) {
                return std::nullopt;
            }
            core::result<core::json::document> parsed = core::json::document::parse(kit::clipboard_text());
            if (!parsed.has_value() || !menu.fits(parsed.value().root())) {
                return std::nullopt;
            }
            return std::move(parsed).value();
        }

        void copy_value(const field_menu &menu) {
            kit::set_clipboard_text(core::json::document::from_value(menu.value).to_string());
        }

        /// <summary>
        /// The entry that pins or unpins the row's whole value; true in the frame it is chosen.
        /// </summary>
        [[nodiscard]] bool pin_item(const property_field_marks &marks) {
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
    }

    void draw_copy_name_menu(bool requested, std::string_view item, std::string_view name) {
        if (requested) {
            kit::open_popup(COPY_NAME_MENU_KEY);
        }
        const kit::context_menu menu(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
        if (menu.open()) {
            copy_name_item(item, name);
        }
    }

    field_menu_reply draw_field_menu(const row_clicks &clicks, const field_menu &menu) {
        field_menu_reply reply = {};
        if (clicks.copy) {
            copy_value(menu);
        }
        if (clicks.paste) {
            reply.pasted = clipboard_value(menu);
        }
        if (clicks.menu) {
            kit::store_bool(PASTE_FITS_KEY, clipboard_value(menu).has_value());
            kit::open_popup(COPY_NAME_MENU_KEY);
        }
        // Read in the row's window: the menu is a window of its own.
        const bool fits = kit::stored_bool(PASTE_FITS_KEY);
        const kit::context_menu popup(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
        if (!popup.open()) {
            return reply;
        }
        reply.reset = kit::menu_item(RESET_VALUE_ITEM, {.label = RESET_VALUE_ITEM, .enabled = menu.resets});
        if (kit::menu_item(COPY_VALUE_ITEM, {.label = COPY_VALUE_ITEM, .shortcut = "Shift+right click"})) {
            copy_value(menu);
        }
        const kit::menu_item_props paste = {.label = PASTE_VALUE_ITEM, .shortcut = "Shift+click", .enabled = fits};
        if (kit::menu_item(PASTE_VALUE_ITEM, paste)) {
            reply.pasted = clipboard_value(menu);
        }
        kit::menu_separator();
        for (const value_form &form : menu.forms) {
            if (form.id != menu.form && kit::menu_item(form.item, {.label = form.item})) {
                reply.form = form.id;
            }
        }
        copy_name_item(COPY_FIELD_NAME_ITEM, menu.name);
        reply.pin = menu.marks.marks.pinnable && pin_item(menu.marks);
        return reply;
    }

    void copy_name_item(std::string_view item, std::string_view name) {
        if (kit::menu_item(item, {.label = item})) {
            kit::set_clipboard_text(name);
        }
    }
}
