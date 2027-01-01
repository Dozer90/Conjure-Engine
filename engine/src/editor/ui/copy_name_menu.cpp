#include "editor/ui/copy_name_menu.h"

#include "editor/kit/colour_forms.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/panels/inspector_selection.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/result.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // Whether the clipboard held a value the row takes when its menu opened, in the window's state.
        constexpr std::string_view PASTE_FITS_KEY = "paste_fits";
        constexpr std::string_view WRONG_ASSET_KEY = "paste_wrong_asset";
        constexpr std::string_view WRONG_ASSET_HINT = "This field takes a different kind of asset.";

        /// <summary>
        /// True for the editor's three and four channel colour rows.
        /// </summary>
        [[nodiscard]] bool colour_menu(const field_menu &menu) noexcept {
            return !menu.forms.empty() && menu.forms.front().id == COLOUR_FORMS.front().id;
        }

        [[nodiscard]] std::span<f32> visible_colour(const field_menu &menu, std::array<f32, 4> &channels) {
            const usize count = menu.alpha && menu.value.size() == 4 ? 4 : 3;
            for (usize index = 0; index < count; ++index) {
                channels[index] = menu.value[index].as_f32();
            }
            return std::span(channels).first(count);
        }

        /// <summary>
        /// The clipboard's text as a value the field takes. Colours also accept all five clipboard forms. A field
        /// that takes none does not read the clipboard.
        /// </summary>
        [[nodiscard]] std::optional<core::json::document> clipboard_value(
          const field_menu &menu,
          usize *colourChannels = nullptr
        ) {
            kit::store_bool(WRONG_ASSET_KEY, false);
            if (!menu.fits) {
                return std::nullopt;
            }
            if (colour_menu(menu)) {
                std::array<f32, 4> channels = {};
                const auto shown = visible_colour(menu, channels);
                if (!kit::detail::read_colour(kit::clipboard_text(), shown, menu.hdr, colourChannels)) {
                    return std::nullopt;
                }
                auto next = core::json::document::array();
                for (const f32 channel : shown) {
                    next.push_back(channel);
                }
                if (shown.size() < menu.value.size()) {
                    next.push_back(menu.value[3].as_f64());
                }
                if (!menu.fits(next.root())) {
                    return std::nullopt;
                }
                return next;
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
            const bool available = !covered && !marks.marks.pinDisabled;
            const bool chosen = kit::menu_item(item, {.label = item, .shortcut = "Alt+click", .enabled = available});
            if (!available) {
                (void) kit::tooltip(marks.pinLabel);
            }
            return chosen;
        }
    }

    std::string_view displayed_form(
      std::span<const value_form> forms,
      std::string_view chosen,
      std::string_view fallback,
      bool hdr
    ) {
        const auto selected = std::ranges::find(forms, chosen, &value_form::id);
        const auto known = selected == forms.end() ? std::ranges::find(forms, fallback, &value_form::id) : selected;
        if (known == forms.end() || (hdr && (known->id == "hex" || known->id == "integer"))) {
            return forms.front().id;
        }
        return known->id;
    }

    std::string_view colour_form(const editor_context &context, std::string_view key, bool hdr) {
        const auto &settings = context.user_settings();
        const auto found = settings.valueForms.find(key);
        const auto chosen = found != settings.valueForms.end() ? std::string_view(found->second) : std::string_view();
        return displayed_form(COLOUR_FORMS, chosen, settings.colourForm, hdr);
    }

    void keep_form(editor_context &context, std::string_view key, std::string_view form, bool *warned) {
        // Change just this property, both in memory and when merging with the settings other editors share.
        set_value_form(context.user_settings(), key, form);
        if (!context.keeps_column_widths()) {
            return;
        }
        const auto written = update_user_settings(context.user_config_directory(), [key, form](auto &settings) {
            set_value_form(settings, key, form);
        });
        if (!written.has_value() && !context.user_config_directory().empty() &&
          (warned == nullptr || !std::exchange(*warned, true))) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text(
                "Couldn't save the value format.",
                written.get_error().message(),
                support::SESSION_CHOICE
              )
            );
        }
    }

    std::string_view form_menu(
      std::string_view title,
      std::span<const value_form> forms,
      std::string_view current,
      bool hdr
    ) {
        const kit::menu choices(title, {.label = title});
        if (choices.open()) {
            for (const auto &form : forms) {
                const bool packed = form.id == "hex" || form.id == "integer";
                const bool allowed = !hdr || !packed;
                if (kit::menu_item(form.id, {.label = form.item, .checked = current == form.id, .enabled = allowed})) {
                    return form.id;
                }
                if (!allowed) {
                    (void) kit::tooltip("Hex can't hold colours brighter than white.");
                }
            }
        }
        return {};
    }

    void copy_colour_as(std::span<const f32> channels, bool hdr) {
        const auto chosen = form_menu("Copy As", COLOUR_FORMS, {});
        if (!chosen.empty()) {
            kit::set_clipboard_text(kit::detail::colour_text(channels, hdr, chosen));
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

    void refuse_asset_paste() {
        kit::store_bool(WRONG_ASSET_KEY, true);
    }

    field_menu_reply draw_field_menu(const row_clicks &clicks, const field_menu &menu) {
        field_menu_reply reply = {};
        if (clicks.copy && !menu.singleOnly) {
            copy_value(menu);
        }
        const auto pasteValue = [&] {
            reply.pasted = clipboard_value(menu, &reply.colourChannels);
            if (kit::stored_bool(WRONG_ASSET_KEY)) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Couldn't paste. {}", WRONG_ASSET_HINT);
            }
        };
        if (clicks.paste) {
            pasteValue();
        }
        if (clicks.menu) {
            kit::store_bool(PASTE_FITS_KEY, clipboard_value(menu).has_value());
            kit::open_popup(COPY_NAME_MENU_KEY);
        }
        // Read in the row's window: the menu is a window of its own.
        const bool fits = kit::stored_bool(PASTE_FITS_KEY);
        const bool wrongAsset = !fits && kit::stored_bool(WRONG_ASSET_KEY);
        const kit::context_menu popup(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
        if (!popup.open()) {
            return reply;
        }
        if (menu.priority) {
            reply.showPriority = kit::menu_item("show_priority", {.label = "Show Priority List"});
        }
        reply.reset = kit::menu_item(RESET_VALUE_ITEM, {.label = RESET_VALUE_ITEM, .enabled = menu.resets});
        if (!menu.forms.empty()) {
            reply.form = form_menu("Show As", menu.forms, menu.form, menu.hdr);
        }
        if (menu.singleOnly) {
            const auto label = colour_menu(menu) ? "Copy As" : COPY_VALUE_ITEM;
            (void) kit::menu_item(label, {.label = label, .enabled = false});
            (void) kit::tooltip(SINGLE_OBJECT_HINT);
        } else if (colour_menu(menu)) {
            std::array<f32, 4> channels = {};
            copy_colour_as(visible_colour(menu, channels), menu.hdr);
        } else if (kit::menu_item(COPY_VALUE_ITEM, {.label = COPY_VALUE_ITEM, .shortcut = "Shift+right click"})) {
            copy_value(menu);
        }
        const std::string_view paste = colour_menu(menu) ? "Paste" : PASTE_VALUE_ITEM;
        if (kit::menu_item(paste, {.label = paste, .shortcut = "Shift+click", .enabled = fits})) {
            pasteValue();
        } else if (wrongAsset) {
            (void) kit::tooltip(WRONG_ASSET_HINT);
        }
        kit::menu_separator();
        if (menu.singleOnly) {
            (void) kit::menu_item(COPY_FIELD_NAME_ITEM, {.label = COPY_FIELD_NAME_ITEM, .enabled = false});
            (void) kit::tooltip(SINGLE_OBJECT_HINT);
        } else {
            copy_name_item(COPY_FIELD_NAME_ITEM, menu.name);
        }
        reply.pin = menu.marks.marks.pinnable && pin_item(menu.marks);
        return reply;
    }

    void copy_name_item(std::string_view item, std::string_view name) {
        if (kit::menu_item(item, {.label = item})) {
            kit::set_clipboard_text(name);
        }
    }
}
