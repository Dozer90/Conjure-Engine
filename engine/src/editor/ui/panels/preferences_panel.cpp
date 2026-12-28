#include "conjure/editor/ui/panels/preferences_panel.h"

#include "editor/core/property_help.h"
#include "editor/ui/box_selection_cards.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/settings_window.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/json/value.h"
#include "conjure/engine/engine_config.h"
#include "conjure/platform/motion.h"
#include "conjure/rhi/backend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::array<settings_page, 6> PREFERENCE_PAGES = {{
            {preferences_panel::GRAPHICS_PAGE, "Graphics"},
            {preferences_panel::SCENE_VIEW_PAGE, "Scene View"},
            {preferences_panel::INSPECTOR_PAGE, "Inspector"},
            {preferences_panel::UNDO_HISTORY_PAGE, "Undo History"},
            {preferences_panel::THEMES_PAGE, "Themes"},
            {preferences_panel::CODE_FONT_PAGE, "Code Font"},
        }};

        constexpr std::string_view BACKEND = "graphicsBackend";
        constexpr std::string_view VALIDATION = "gpuValidation";
        constexpr std::string_view BOX_SELECTION = "boxSelection";
        constexpr std::string_view PRECISE = "preciseIntersect";
        constexpr std::string_view EXPOSURE = "matchGameExposure";
        constexpr std::string_view ROTATION = "rotationForm";
        constexpr std::string_view COLOUR = "colourForm";
        constexpr std::string_view STEPS = "undoSteps";
        constexpr std::string_view SIZE_LIMIT = "undoSizeMib";
        constexpr std::string_view WARN = "warnUnrecorded";
        constexpr std::string_view THEME = "activeTheme";
        constexpr std::string_view LIGATURES = "codeLigatures";

        /// <summary>
        /// A row: its member of editor.preferences.get, its page, and its label.
        /// </summary>
        struct preference {
            std::string_view key = {};
            std::string_view page = {};
            std::string_view label = {};
        };

        constexpr std::array<preference, 12> PREFERENCES = {{
            {BACKEND, preferences_panel::GRAPHICS_PAGE, "Backend"},
            {VALIDATION, preferences_panel::GRAPHICS_PAGE, "GPU validation"},
            {BOX_SELECTION, preferences_panel::SCENE_VIEW_PAGE, "Box selection"},
            {PRECISE, preferences_panel::SCENE_VIEW_PAGE, "Precise Intersect"},
            {EXPOSURE, preferences_panel::SCENE_VIEW_PAGE, "Match game exposure"},
            {ROTATION, preferences_panel::INSPECTOR_PAGE, "Rotation"},
            {COLOUR, preferences_panel::INSPECTOR_PAGE, "Colour"},
            {STEPS, preferences_panel::UNDO_HISTORY_PAGE, "Steps"},
            {SIZE_LIMIT, preferences_panel::UNDO_HISTORY_PAGE, "Size"},
            {WARN, preferences_panel::UNDO_HISTORY_PAGE, "Warn when Undo isn't possible"},
            {THEME, preferences_panel::THEMES_PAGE, "Theme"},
            {LIGATURES, preferences_panel::CODE_FONT_PAGE, "Code ligatures"},
        }};

        // The fields' widths at 100 % UI scale.
        constexpr f32 PREFERENCE_CHOICE_WIDTH = 160.0f;
        constexpr f32 PREFERENCE_NUMBER_WIDTH = 110.0f;

        constexpr f64 MIB_IN_GIB = 1024.0;

        [[nodiscard]] std::string_view preference_label(std::string_view key) noexcept {
            const auto found = std::find_if(PREFERENCES.begin(), PREFERENCES.end(), [key](const preference &entry) {
                return entry.key == key;
            });
            return found != PREFERENCES.end() ? found->label : std::string_view();
        }

        /// <summary>
        /// A choice that is stored but not offered: a backend of another platform's build.
        /// </summary>
        [[nodiscard]] bool is_offered_backend(engine::rhi_backend_choice choice) noexcept {
            switch (choice) {
                case engine::rhi_backend_choice::AUTO:
                    return true;
                case engine::rhi_backend_choice::D3D12:
                    return rhi::is_backend_compiled(rhi::graphics_backend::D3D12);
                case engine::rhi_backend_choice::VULKAN:
                    return rhi::is_backend_compiled(rhi::graphics_backend::VULKAN);
                case engine::rhi_backend_choice::NULL_DEVICE:
                    return false;
            }
            return false;
        }

        [[nodiscard]] std::string gib_text(u32 sizeMib) {
            // Rounded up, so the size it names is enough.
            const f64 size = std::ceil(static_cast<f64>(sizeMib) * 1000.0 / MIB_IN_GIB) / 1000.0;
            return std::format("{} GB", size);
        }
    }

    preferences_panel::preferences_panel() :
        editor_panel("Preferences"),
        mWindow(std::make_unique<settings_window>()) {}

    preferences_panel::~preferences_panel() = default;

    void preferences_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_window(settings_window::SIZE);
    }

    void preferences_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        if (shell.close_requested()) {
            mNeededSizeMib.reset();
        }
        const settings_page *page = mWindow->begin(shell, PREFERENCE_PAGES, [this](const settings_page &candidate) {
            settings_match best = settings_match::NONE;
            for (const preference &entry : PREFERENCES) {
                if (entry.page != candidate.key) {
                    continue;
                }
                best = std::max(best, mWindow->match_row({entry.label, entry.key}, help::preference_text(entry.key)));
            }
            return best;
        });
        if (page == nullptr) {
            return;
        }
        if (page->key != SCENE_VIEW_PAGE) {
            mCardSeconds = 0.0;
        }
        kit::property_grid grid(GRID_KEY, {.page = true});
        kit::property_section section(grid, page->key, {.title = page->title});
        draw_page(context, section, page->key);
    }

    void preferences_panel::show_page(std::string_view key) {
        mWindow->select(key);
        mWindow->set_query({});
    }

    void preferences_panel::ask_for_undo_size(u32 sizeMib) {
        mNeededSizeMib = sizeMib;
        show_page(UNDO_HISTORY_PAGE);
    }

    bool preferences_panel::take_themes_request() noexcept {
        return std::exchange(mThemesRequested, false);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    bool preferences_panel::shows(std::string_view key) const {
        return mWindow->shows({preference_label(key), help::preference_text(key), key});
    }

    void preferences_panel::draw_page(
      editor_context &context,
      kit::property_section &section,
      std::string_view page
    ) {
        const editor_user_settings &settings = context.user_settings();
        if (page == GRAPHICS_PAGE) {
            std::vector<std::string_view> ids = {};
            std::vector<std::string_view> names = {};
            constexpr std::array<std::pair<engine::rhi_backend_choice, std::string_view>, 3> BACKENDS = {{
                {engine::rhi_backend_choice::AUTO, "Auto"},
                {engine::rhi_backend_choice::D3D12, "D3D12"},
                {engine::rhi_backend_choice::VULKAN, "Vulkan"},
            }};
            for (const auto &[choice, name] : BACKENDS) {
                if (is_offered_backend(choice)) {
                    ids.push_back(engine::to_string(choice));
                    names.push_back(name);
                }
            }
            draw_choice(context, section, BACKEND, ids, names, engine::to_string(settings.graphicsBackend));
            const std::array<std::string_view, 3> levels = {
                engine::to_string(engine::gpu_validation_level::OFF),
                engine::to_string(engine::gpu_validation_level::DEBUG_LAYER),
                engine::to_string(engine::gpu_validation_level::GPU_BASED),
            };
            constexpr std::array<std::string_view, 3> LEVEL_NAMES = {"Off", "Debug layer", "GPU based"};
            draw_choice(
              context, section, VALIDATION, levels, LEVEL_NAMES, engine::to_string(settings.gpuValidation)
            );
        } else if (page == SCENE_VIEW_PAGE) {
            draw_box_selection(context, section);
            draw_flag(context, section, PRECISE, settings.preciseIntersect);
            draw_flag(context, section, EXPOSURE, settings.matchGameExposure);
        } else if (page == INSPECTOR_PAGE) {
            section.subheading("Default Inspector Mode");
            const auto draw_forms = [&](
              std::string_view key,
              std::span<const value_form> forms,
              std::string_view current
            ) {
                std::vector<std::string_view> ids = {};
                std::vector<std::string_view> names = {};
                for (const value_form &form : forms) {
                    ids.push_back(form.id);
                    names.push_back(form.item);
                }
                draw_choice(context, section, key, ids, names, current);
            };
            draw_forms(ROTATION, ROTATION_FORMS, settings.rotationForm);
            draw_forms(COLOUR, COLOUR_FORMS, settings.colourForm);
        } else if (page == UNDO_HISTORY_PAGE) {
            draw_undo_history(context, section);
        } else if (page == THEMES_PAGE) {
            draw_themes(context, section);
        } else if (page == CODE_FONT_PAGE) {
            draw_flag(context, section, LIGATURES, settings.codeLigatures);
        }
    }

    void preferences_panel::draw_box_selection(editor_context &context, kit::property_section &section) {
        if (!shows(BOX_SELECTION)) {
            return;
        }
        // Asked each time the pictures start, so a change of the system's setting is seen without a restart.
        if (mCardSeconds == 0.0) {
            mCardsStill = platform::reduced_motion();
        }
        std::optional<box_selection> pressed = {};
        {
            const kit::property_row row(section, BOX_SELECTION, {
              .label = preference_label(BOX_SELECTION), .hint = help::preference_text(BOX_SELECTION),
              .height = box_selection_cards_size(section.values_width()).y,
            });
            const kit::rect &values = row.values();
            pressed = box_selection_cards(
              values.min, values.width(), context.user_settings().boxSelection, mCardSeconds, mCardsStill
            );
        }
        mCardSeconds += static_cast<f64>(kit::frame_seconds());
        if (mCardSeconds >= BOX_CARD_SECONDS) {
            mCardSeconds = 0.0;
        }
        if (pressed.has_value()) {
            send(context, BOX_SELECTION, core::json::init_value(to_string(*pressed)).to_document());
        }
        draw_problem(section, BOX_SELECTION);
    }

    void preferences_panel::draw_themes(editor_context &context, kit::property_section &section) {
        if (!shows(THEME)) {
            return;
        }
        {
            const kit::property_row row(section, THEME, {
              .label = preference_label(THEME), .hint = help::preference_text(THEME),
            });
            // One with a problem is no choice: the Themes panel lists it with what is wrong.
            std::vector<std::string_view> names = {};
            for (const theme_entry &entry : context.themes().entries()) {
                if (entry.valid()) {
                    names.emplace_back(entry.name);
                }
            }
            const std::string_view current = context.themes().requested();
            usize selected = static_cast<usize>(std::find(names.begin(), names.end(), current) - names.begin());
            const kit::enum_field_props props = {.names = names, .placeholder = current};
            if (kit::enum_field(VALUE_KEY, selected, props, setting_slot(row, PREFERENCE_CHOICE_WIDTH)).committed &&
                selected < names.size()) {
                const std::string name(names[selected]);
                mErrorRow = THEME;
                mLastError.clear();
                (void) support::succeeded(
                  support::run_status(context, "editor.theme.set", core::json::object({{"name", name}})), mLastError
                );
            }
        }
        draw_problem(section, THEME);
        const kit::property_row row(section, EDIT_THEMES_KEY, {});
        const kit::button_props edit = {.label = "Edit Themes..."};
        const kit::kit_context &kit = kit::require_kit();
        const kit::rect line = row.line(0);
        // Rounded up: a pixel less than its label needs would cut it.
        const f32 width = std::min(std::ceil(kit::measure(edit, kit.metrics(), kit.tokens()).x), line.width());
        const kit::rect slot = kit::rect::at(line.min, math::vec2(width, line.height()));
        mThemesRequested = kit::button(EDIT_THEMES_KEY, edit, slot) || mThemesRequested;
    }

    void preferences_panel::draw_undo_history(editor_context &context, kit::property_section &section) {
        const editor_user_settings &settings = context.user_settings();
        if (shows(STEPS)) {
            {
                const kit::property_row row(section, STEPS, {
                  .label = preference_label(STEPS), .hint = help::preference_text(STEPS),
                });
                const std::string range = std::format(
                  "Steps takes a whole number from {} to {}.", MIN_UNDO_STEPS, MAX_UNDO_STEPS
                );
                const std::optional<f64> edited = draw_number(
                  row, STEPS, static_cast<f64>(settings.undoSteps), static_cast<f64>(MIN_UNDO_STEPS),
                  static_cast<f64>(MAX_UNDO_STEPS), 1.0, 0, {}, range
                );
                if (edited.has_value()) {
                    send(context, STEPS, core::json::init_value(static_cast<i64>(std::llround(*edited))).to_document());
                }
            }
            draw_problem(section, STEPS);
        }
        if (shows(SIZE_LIMIT)) {
            {
                const kit::property_row row(section, SIZE_LIMIT, {
                  .label = preference_label(SIZE_LIMIT), .hint = help::preference_text(SIZE_LIMIT),
                });
                // Kept in whole MiB, shown in GB: a size between two GB steps reads back exactly.
                const f64 least = static_cast<f64>(MIN_UNDO_SIZE_MIB) / MIB_IN_GIB;
                const f64 most = static_cast<f64>(MAX_UNDO_SIZE_MIB) / MIB_IN_GIB;
                const std::optional<f64> edited = draw_number(
                  row, SIZE_LIMIT, static_cast<f64>(settings.undoSizeMib) / MIB_IN_GIB, least, most, 0.0625, -1, "GB",
                  std::format("Size takes a number of GB from {} to {}.", least, most)
                );
                if (edited.has_value()) {
                    const i64 mib = static_cast<i64>(std::llround(*edited * MIB_IN_GIB));
                    send(context, SIZE_LIMIT, core::json::init_value(mib).to_document());
                }
            }
            draw_problem(section, SIZE_LIMIT);
            if (mNeededSizeMib.has_value() && context.user_settings().undoSizeMib >= *mNeededSizeMib) {
                mNeededSizeMib.reset();
            }
            if (mNeededSizeMib.has_value()) {
                const std::string text = std::format(
                  "To undo your change, Size must be at least {}. Raise it, then make the change again.",
                  gib_text(*mNeededSizeMib)
                );
                support::section_note(section, text, kit::colour_token::WARNING);
            }
        }
        draw_flag(context, section, WARN, settings.warnUnrecorded);
    }

    void preferences_panel::draw_choice(
      editor_context &context,
      kit::property_section &section,
      std::string_view key,
      std::span<const std::string_view> ids,
      std::span<const std::string_view> names,
      std::string_view current
    ) {
        if (!shows(key)) {
            return;
        }
        {
            const kit::property_row row(section, key, {
              .label = preference_label(key), .hint = help::preference_text(key),
            });
            usize selected = static_cast<usize>(std::find(ids.begin(), ids.end(), current) - ids.begin());
            const kit::enum_field_props props = {.names = names, .placeholder = current};
            if (kit::enum_field(VALUE_KEY, selected, props, setting_slot(row, PREFERENCE_CHOICE_WIDTH)).committed &&
                selected < ids.size()) {
                const std::string id(ids[selected]);
                send(context, key, core::json::init_value(id).to_document());
            }
        }
        draw_problem(section, key);
    }

    void preferences_panel::draw_flag(
      editor_context &context,
      kit::property_section &section,
      std::string_view key,
      bool checked
    ) {
        if (!shows(key)) {
            return;
        }
        {
            const std::string_view label = preference_label(key);
            const kit::property_row row(section, key, {.label = label, .hint = help::preference_text(key)});
            if (kit::checkbox(VALUE_KEY, {.checked = checked, .name = label}, row.line(0))) {
                send(context, key, core::json::init_value(!checked).to_document());
            }
        }
        draw_problem(section, key);
    }

    std::optional<f64> preferences_panel::draw_number(
      const kit::property_row &row,
      std::string_view key,
      f64 stored,
      f64 minimum,
      f64 maximum,
      f64 speed,
      i32 decimals,
      std::string_view unit,
      std::string_view range
    ) {
        f64 number = mHeldRow == key ? mHeldNumber : stored;
        const kit::number_field_props props = {
          .speed = speed,
          .minimum = minimum,
          .maximum = maximum,
          .decimals = decimals,
          .unit = unit,
          .rounded = decimals < 0,
        };
        const kit::rect slot = setting_slot(row, PREFERENCE_NUMBER_WIDTH);
        const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, slot);
        if (edit.started && mErrorRow == key) {
            mLastError.clear();
        }
        if (edit.refused) {
            mErrorRow = key;
            mLastError = range;
        }
        if (edit.started || edit.changed) {
            mHeldRow = key;
            mHeldNumber = number;
        }
        if (edit.committed || edit.cancelled) {
            mHeldRow.clear();
        }
        // An edit that ends where it began sends nothing. The field shows three decimals at most, so a text that was
        // only confirmed can be a little off the number behind it.
        if (edit.committed && std::llround(number * 1000.0) != std::llround(stored * 1000.0)) {
            return number;
        }
        return std::nullopt;
    }

    void preferences_panel::send(
      editor_context &context,
      std::string_view key,
      const core::json::document &value
    ) {
        core::json::document args = core::json::document::object();
        args.set(key, value);
        mErrorRow = key;
        mLastError.clear();
        (void) support::succeeded(
          support::run_status(context, "editor.preferences.set", std::move(args)), mLastError
        );
    }

    void preferences_panel::draw_problem(kit::property_section &section, std::string_view key) const {
        if (mErrorRow == key && !mLastError.empty()) {
            support::section_note(section, mLastError, kit::colour_token::ERR);
        }
    }
}
