#include "conjure/editor/ui/panels/theme_editor_panel.h"

#include "editor/kit/colour_forms.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/ui/theme_applier.h"

#include "conjure/core/json/document.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view THEME_EDITOR_PANEL_STRIP_KEY = "tools";
        constexpr std::string_view THEME_EDITOR_PANEL_VALUE_KEY = "value";
        constexpr std::string_view STOPS_KEY = "stops";

        // The grid's sections (their keys keep their open state).
        constexpr std::string_view THEME_SECTION = "theme";
        constexpr std::string_view FILES_SECTION = "files";
        constexpr std::string_view COLOURS_SECTION = "colours";
        constexpr std::string_view CHROME_SECTION = "chrome";
        constexpr std::string_view FONTS_SECTION = "fonts";
        constexpr std::string_view METRICS_SECTION = "metrics";

        constexpr std::array<std::string_view, 3> FILL_KINDS = {"Flat", "Linear", "Radial"};

        // The rows of a chrome fill, in sentence words as the panel's other rows, the colour roles' and the fills'
        // among them (key_title).
        constexpr std::string_view KIND_LABEL = "Kind";
        constexpr std::string_view COLOUR_LABEL = "Colour";
        constexpr std::string_view ANGLE_LABEL = "Angle";
        constexpr std::string_view CENTRE_LABEL = "Centre";
        constexpr std::string_view STOPS_LABEL = "Stops";

        // The rows' other labels, as drawn (the label slot is the widest of them, label_slot()), and the keys of the
        // chrome's colours and fills in the theme file, which their rows show as words (key_title).
        constexpr std::array<std::string_view, 10> ROW_LABELS = {
            "Name", "File", "Import", "Export", "UI font", "Code font", "Size", "Font files", "Rounding", "Density",
        };
        constexpr std::array<std::string_view, 3> CHROME_COLOUR_NAMES = {"statusText", "grid", "gridMajor"};
        constexpr std::array<std::string_view, 4> FILL_NAMES = {"title", "toolbar", "status", "viewportBackdrop"};
        constexpr std::array<std::string_view, 5> FILL_ROW_LABELS = {
            KIND_LABEL, COLOUR_LABEL, ANGLE_LABEL, CENTRE_LABEL, STOPS_LABEL,
        };

        // The words a key of the theme file reads as where its spelling has no break for sentence words to split at.
        struct key_words {
            std::string_view key = {};
            std::string_view words = {};
        };
        constexpr std::array<key_words, 2> KEY_WORDS = {{
            {"tabbar", "Tab bar"},
            {"line2", "Line 2"},
        }};

        constexpr std::array<std::string_view, 3> DENSITIES = {"Compact", "Comfortable", "Spacious"};

        // The roles no readability rule reads (3.15, rule ALPHA): only these may be translucent.
        constexpr std::array<std::string_view, 14> TRANSLUCENT_ROLES = {
            "tabbar", "menu", "line", "line2", "control", "controlLine", "persistSoft", "prefab", "prefabLine",
            "script", "warning", "error", "overlay", "frame",
        };

        constexpr std::string_view RELOAD_FONTS_HINT =
          "Reads the font files again: <user configuration folder>/fonts and the editor's fonts folder hold "
          "<Family>-Regular.ttf or <Family>.ttf (an .otf only with TrueType outlines). Reload after installing one.";

        // The drag speeds of the number fields: a fill's angle in degrees, a radial centre in fractions of the area,
        // the rounding in pixels.
        constexpr f64 THEME_EDITOR_PANEL_ANGLE_SPEED = 1.0;
        constexpr f64 CENTRE_SPEED = 0.005;
        constexpr f64 ROUNDING_SPEED = 0.1;
        constexpr f64 FONT_SIZE_SPEED = 0.1;
        constexpr f64 FULL_TURN = 360.0;

        /// <summary>
        /// How a row named by a member of the theme file reads (3.16.12): its key's words as its label (key_title), and
        /// a tooltip naming the member in the file ("colours.accentSoft in the theme file").
        /// </summary>
        struct file_row {
            std::string label = {};
            std::string hint = {};
        };

        /// <summary>
        /// The file_row of the member at 'path' ("chrome.viewportBackdrop") whose key is 'key'.
        /// </summary>
        [[nodiscard]] file_row file_row_of(std::string_view key, std::string_view path) {
            return file_row{
              .label = theme_editor_panel::key_title(key),
              .hint = std::format("{} in the theme file", path),
            };
        }

        [[nodiscard]] core::error invalid_argument(std::string message) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(message));
        }

        /// <summary>
        /// What to do about an entry another one shadows: the commands act by name, so it offers no action.
        /// </summary>
        [[nodiscard]] std::string shadowed_hint(const theme_entry &entry) {
            return std::format(
              "Another theme is named {} first: rename this file's theme, or remove {} from the themes folder.",
              entry.name,
              entry.fileName
            );
        }

        /// <summary>
        /// A path typed into the panel: UTF-8, trimmed, quotes removed; INVALID_ARGUMENT unless absolute.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> typed_path(std::string_view text) {
            const std::string_view trimmed = support::trim_path_text(text);
            if (trimmed.empty()) {
                return invalid_argument("Type the full path of a theme file.");
            }
            const std::filesystem::path path = support::path_from_utf8(trimmed).lexically_normal();
            if (!path.is_absolute()) {
                return invalid_argument(
                  std::format("'{}' is not a full path (start at the drive or the root).", trimmed)
                );
            }
            return path;
        }

        /// <summary>
        /// The longest prefix of 'text' of at most 'bytes' bytes that ends at a UTF-8 character boundary.
        /// </summary>
        [[nodiscard]] std::string_view cut_utf8(std::string_view text, usize bytes) noexcept {
            if (text.size() <= bytes) {
                return text;
            }
            usize length = bytes;
            while (length > 0 && (static_cast<u8>(text[length]) & 0xC0u) == 0x80u) {
                --length;
            }
            return text.substr(0, length);
        }

        /// <summary>
        /// True when a problem concerns the member at 'path' or, with 'inside', one inside it ("colours.text",
        /// "chrome.status.linear.stops[2]").
        /// </summary>
        [[nodiscard]] bool has_problem(
          std::span<const theme_problem> problems,
          std::string_view path,
          bool inside = true
        ) noexcept {
            return std::any_of(problems.begin(), problems.end(), [path, inside](const theme_problem &problem) {
                const std::string_view at = problem.path;
                const bool below = inside && core::str::starts_with(at, path) && at.size() > path.size() &&
                  (at[path.size()] == '.' || at[path.size()] == '[');
                return at == path || below;
            });
        }

        /// <summary>
        /// The INVALID mark of a field while a problem concerns its member ('path') or, with 'inside', one inside it.
        /// </summary>
        [[nodiscard]] kit::field_mark_flags marks_of(
          std::span<const theme_problem> problems,
          std::string_view path,
          bool inside = true
        ) {
            return has_problem(problems, path, inside) ? kit::field_mark_flags::INVALID : kit::field_mark_flags::NONE;
        }

        /// <summary>
        /// True when a number field changed a value: a NaN it holds (a theme a rule refuses) stays the same value.
        /// </summary>
        [[nodiscard]] bool differs(f32 after, f32 before) noexcept {
            return after != before && !(std::isnan(after) && std::isnan(before));
        }

        /// <summary>
        /// A line of the Theme section in CAPTION, wrapped at the section's width so it is read whole: what the last
        /// action did, the state of the copy, a problem. Nothing for an empty text.
        /// </summary>
        void status_line(kit::property_section &section, std::string_view text, kit::colour_token colour) {
            support::section_note(section, text, colour);
        }

        /// <summary>
        /// A colour row labelled 'label', its tooltip 'hint' (none when empty; a cut label shows whole in place): the
        /// row shows its channels or a packed value alongside a swatch, which opens the picker. All theme colours
        /// share a display choice, independent of the theme being edited. Both field and picker show the
        /// alpha only when 'alpha' allows. The theme keeps whole steps of 255, the nearest to a number. True when the
        /// colour changed; a colour that may not be translucent is made opaque by an edit, as the readability rules
        /// read it.
        /// </summary>
        bool colour_row(
          editor_context &context,
          kit::property_section &section,
          std::string_view key,
          std::string_view fieldKey,
          std::string_view label,
          std::string_view hint,
          theme_colour &colour,
          bool alpha,
          kit::field_mark_flags marks
        ) {
            const kit::property_row row(section, key, {.label = label, .hint = hint});
            const theme_colour before = colour;
            kit::colour_field_props props = {};
            props.alpha = alpha;
            props.marks = marks;
            constexpr f32 STEPS = 255.0f;
            std::array<f32, 4> channels = {colour.r / STEPS, colour.g / STEPS, colour.b / STEPS, colour.a / STEPS};
            constexpr std::string_view FORM_KEY = "theme.colour";
            const auto form = colour_form(context, FORM_KEY, false);
            const auto visible = std::span(channels).first(alpha ? 4 : 3);
            (void) kit::detail::colour_row(fieldKey, visible, props, row.line(0), form);
            if (row.menu_requested()) {
                kit::open_popup(COPY_NAME_MENU_KEY);
            }
            const kit::context_menu popup(COPY_NAME_MENU_KEY, {.target = kit::context_target::NONE});
            if (popup.open()) {
                const auto chosen = form_menu("Show As", COLOUR_FORMS, form);
                if (!chosen.empty()) {
                    const bool follows = chosen == context.user_settings().colourForm;
                    keep_form(context, FORM_KEY, follows ? std::string_view() : chosen);
                }
                copy_colour_as(visible, false);
                auto next = channels;
                const auto target = std::span(next).first(visible.size());
                const bool fits = kit::detail::read_colour(kit::clipboard_text(), target, false);
                if (kit::menu_item("Paste", {.label = "Paste", .enabled = fits})) {
                    channels = next;
                }
            }
            colour = kit::shown_colour(channels);
            if (colour == before) {
                return false;
            }
            if (!alpha) {
                colour.a = 255;
            }
            return colour != before;
        }

        /// <summary>
        /// The rows of one chrome fill (at 'path' in the theme, "chrome.status") in a group of its own, keyed 'name'
        /// and read as 'naming' says: its kind (a choice of Flat, Linear and Radial), then a flat colour, or the
        /// gradient's angle (degrees) or centre (fractions of the area) and its stops in the kit's stop editor (2 to 4
        /// linear, 2 to 3 radial; a click on the bar adds one, a handle drags and its colour opens the picker). A
        /// problem marks the field it is about: the kind for one of the fill itself, the colour, the angle, the centre
        /// or the stop editor for one of theirs (a problem of another member under the fill's path, the status text's,
        /// marks none of these). True when a value changed (a drag every frame it moves; a typed number when its edit
        /// commits a new value).
        /// </summary>
        bool fill_rows(
          editor_context &context,
          kit::property_section &section,
          std::string_view name,
          const file_row &naming,
          std::string_view path,
          theme_fill &fill,
          bool alpha,
          std::span<const theme_problem> problems
        ) {
            bool changed = false;
            const usize kind = static_cast<usize>(fill.kind);
            const std::string_view detail = kind < FILL_KINDS.size() ? FILL_KINDS[kind] : std::string_view();
            const kit::property_group_props groupProps = {
              .label = naming.label,
              .detail = detail,
              .hint = naming.hint,
              .defaultOpen = true,
            };
            const kit::property_group group(section, name, groupProps);
            if (!group.open()) {
                return false;
            }
            {
                const kit::property_row row(section, "kind", {.label = KIND_LABEL});
                usize selected = kind;
                const kit::enum_field_props props = {.names = FILL_KINDS, .marks = marks_of(problems, path, false)};
                const bool chosen =
                  kit::enum_field(THEME_EDITOR_PANEL_VALUE_KEY, selected, props, row.line(0)).committed;
                if (chosen && selected < FILL_KINDS.size()) {
                    theme_editor_panel::change_fill_kind(fill, static_cast<theme_fill_kind>(selected));
                    changed = true;
                }
            }
            // The members of the fill's kind: chrome.<fill>.flat, .linear or .radial.
            const std::string_view kindName = fill.kind == theme_fill_kind::RADIAL ? "radial" :
              (fill.kind == theme_fill_kind::LINEAR ? "linear" : "flat");
            const std::string form = std::format("{}.{}", path, kindName);
            if (fill.kind == theme_fill_kind::FLAT) {
                const kit::field_mark_flags marks = marks_of(problems, form);
                const bool edited = colour_row(
                  context,
                  section, "colour", THEME_EDITOR_PANEL_VALUE_KEY, COLOUR_LABEL, {}, fill.colour, alpha, marks
                );
                return edited || changed;
            }
            // A number counts when its value changed: a drag writes it live, a typed edit only as it commits (the
            // field reports each keystroke of the text as a change), so typing alone makes no working copy.
            if (fill.kind == theme_fill_kind::LINEAR) {
                const kit::property_row row(section, "angle", {.label = ANGLE_LABEL});
                const kit::number_field_props props = {
                  .speed = THEME_EDITOR_PANEL_ANGLE_SPEED,
                  .minimum = 0.0,
                  .maximum = FULL_TURN,
                  .marks = marks_of(problems, form + ".angle"),
                  .unit = kit::ANGLE_UNIT,
                };
                const f32 before = fill.angle;
                (void) kit::number_field(THEME_EDITOR_PANEL_VALUE_KEY, fill.angle, props, row.line(0));
                changed = changed || differs(fill.angle, before);
            } else {
                const kit::property_row row(section, "centre", {.label = CENTRE_LABEL});
                std::array<f32, 2> centre = {fill.centre.x, fill.centre.y};
                const kit::vector_field_props props = {
                  .number = {.speed = CENTRE_SPEED, .minimum = 0.0, .maximum = 1.0},
                  .marks = marks_of(problems, form + ".centre"),
                };
                (void) kit::vector_field(THEME_EDITOR_PANEL_VALUE_KEY, centre, props, row.line(0));
                if (differs(centre[0], fill.centre.x) || differs(centre[1], fill.centre.y)) {
                    fill.centre = math::vec2(centre[0], centre[1]);
                    changed = true;
                }
            }
            // The stop editor spans as many value lines as its bar, handles and selected stop's row take.
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            kit::gradient_stops_props props = {};
            props.minStops = MIN_GRADIENT_STOPS;
            props.maxStops = fill.kind == theme_fill_kind::RADIAL ? MAX_RADIAL_STOPS : MAX_LINEAR_STOPS;
            props.alpha = alpha;
            props.marks = marks_of(problems, form + ".stops");
            const f32 height = kit::measure(props, kit.metrics(), tokens).y;
            const f32 line = tokens.px(kit::metric::ROW);
            const f32 gap = tokens.px(kit::metric::GAP_SECTION_ROW);
            const u32 lines = std::max(1u, static_cast<u32>(std::ceil((height + gap) / (line + gap))));
            const kit::property_row row(section, STOPS_KEY, {.label = STOPS_LABEL, .lines = lines});
            const std::vector<theme_gradient_stop> before = fill.stops;
            const kit::rect values = row.values();
            const kit::rect editor = kit::rect::at(values.min, math::vec2(values.width(), height));
            (void) kit::gradient_stops(STOPS_KEY, fill.stops, props, editor);
            if (fill.stops != before) {
                if (!alpha) {
                    for (theme_gradient_stop &stop : fill.stops) {
                        stop.colour.a = 255;
                    }
                }
                changed = true;
            }
            return changed;
        }

        /// <summary>
        /// A path field (its "..." picks a 'kind', a theme file or a folder) and its button on one row: the field
        /// takes what the button leaves. True in the frame the button is pressed; the button is disabled unless
        /// 'buttonEnabled', the field never.
        /// </summary>
        bool path_row(
          kit::property_section &section,
          std::string_view rowKey,
          std::string_view label,
          std::string_view fieldKey,
          kit::path_kind kind,
          std::string &path,
          std::string_view placeholder,
          std::string_view buttonKey,
          std::string_view buttonLabel,
          bool buttonEnabled
        ) {
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const kit::property_row row(section, rowKey, {.label = label});
            const kit::rect values = row.line(0);
            const kit::button_props button = {.label = buttonLabel, .height = kit::control_height::TINY};
            const f32 buttonWidth = std::min(values.width(), kit::measure(button, kit.metrics(), tokens).x);
            const f32 gap = tokens.px(kit::metric::GAP_ROW);
            const f32 fieldRight = std::max(values.min.x, values.max.x - buttonWidth - gap);
            const kit::rect field{values.min, math::vec2(fieldRight, values.max.y)};
            // The path is code (MONO); its placeholder a sentence (BODY), as the Assets import field's.
            const kit::path_field_props props = {
              .kind = kind,
              .filterName = "Themes",
              .extensions = kind == kit::path_kind::OPEN_FILE ? "json" : "",
              .placeholder = placeholder,
            };
            (void) kit::path_field(fieldKey, path, props, field);
            const kit::rect place{math::vec2(values.max.x - buttonWidth, values.min.y), values.max};
            const kit::disabled_scope off(!buttonEnabled);
            return kit::button(buttonKey, button, place);
        }
    }

    f32 theme_editor_panel::label_slot(const kit::kit_context &kit) {
        const kit::text_metrics &metrics = kit.metrics();
        const kit::token_set &tokens = kit.tokens();
        // A group's label sits after its chevron and gap, and its rows' labels are indented as far (one depth).
        const f32 indent = tokens.px(kit::metric::ICON_TINY) + tokens.px(kit::metric::GAP_ICON_TEXT);
        f32 widest = 0.0f;
        for (const std::string_view label : ROW_LABELS) {
            widest = std::max(widest, metrics.measure(kit::type_role::BODY, label).x);
        }
        for (const theme_colour_role &role : theme_colour_roles()) {
            widest = std::max(widest, metrics.measure(kit::type_role::BODY, key_title(role.name)).x);
        }
        for (const std::string_view key : CHROME_COLOUR_NAMES) {
            widest = std::max(widest, metrics.measure(kit::type_role::BODY, key_title(key)).x);
        }
        for (const std::string_view key : FILL_NAMES) {
            widest = std::max(widest, indent + metrics.measure(kit::type_role::BODY, key_title(key)).x);
        }
        for (const std::string_view label : FILL_ROW_LABELS) {
            widest = std::max(widest, indent + metrics.measure(kit::type_role::BODY, label).x);
        }
        // In pixels at 100 %, as property_grid_props::labelWidth takes it, rounded up past the measure's half pixel.
        return std::ceil((widest + 0.5f) / tokens.scale);
    }

    std::string theme_editor_panel::key_title(std::string_view key) {
        for (const key_words &entry : KEY_WORDS) {
            if (entry.key == key) {
                return std::string(entry.words);
            }
        }
        return display::sentence_words(key);
    }

    theme_editor_panel::theme_editor_panel() :
        editor_panel("Themes", false) {}

    theme_editor_panel::~theme_editor_panel() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Panel

    void theme_editor_panel::update(editor_context &context) {
        refresh_preview(context);
    }

    void theme_editor_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_unsaved(unsaved());
        // The list and the grid keep their own padding (3.16.3).
        shell.set_flush(true);
        // Opened from Edit > Preferences it floats: room for the list and a screenful of values at once.
        shell.set_floating_size(math::vec2(FLOATING_WIDTH, FLOATING_HEIGHT));
    }

    void theme_editor_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        if (mSelected.empty() || selected_entry(context) == nullptr) {
            // The selection only: a selection that vanished never drops the working copy.
            const theme_entry *active = context.themes().find(context.themes().active().name);
            mSelected = context.themes().active().name;
            mSelectedFile = active != nullptr ? active->fileName : std::string();
        }
        draw_actions(context);
        // In the panel's window, where Delete asked for it (a popup's id is its window's).
        draw_delete_confirmation(context);
        if (shell.begin_content()) {
            draw_list(context);
            // The label slot holds the widest label ("Viewport backdrop" after its group's chevron), as long as the
            // values keep 190 px, as the Profiler's and Project settings' do.
            const kit::kit_context &kit = kit::require_kit();
            const f32 room = kit::property_label_room(std::max(0.0f, kit::available_width()), kit.tokens());
            // The divider between labels and values drags (#327).
            const kit::property_grid_props props = {
              .pinColumn = false,
              .labelWidth = std::min(label_slot(kit), room),
              .resizable = true,
              .persistScope = "themes",
            };
            kit::property_grid grid(GRID_KEY, props);
            draw_values(context, grid);
        }
        // A field edited this frame shows on the whole editor from the next frame on.
        refresh_preview(context);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Operations

    void theme_editor_panel::select(editor_context &context, std::string_view name, std::string_view fileName) {
        mSelected = std::string(name);
        mSelectedFile = std::string(fileName);
        if (mSelectedFile.empty()) {
            const theme_entry *entry = context.themes().find(name);
            mSelectedFile = entry != nullptr ? entry->fileName : std::string();
        }
        if (mWorking.has_value() && !mUnsaved && !core::str::iequals(mWorking->name, name)) {
            discard(context);
        }
    }

    core::result<void> theme_editor_panel::set_active(editor_context &context, std::string_view name) {
        const core::result<core::json::document> ran = support::run_command(
          context,
          "editor.theme.set",
          core::json::object({{"name", name}})
        );
        if (!ran.has_value()) {
            fail(ran.get_error());
            return ran.get_error();
        }
        const std::string_view active = ran.value().root()["active"].as_string(name);
        const theme_applier *applier = support::theme_applier_of(context);
        if (applier != nullptr && applier->previewing()) {
            // The working copy's preview covers the active theme while the panel is open.
            succeed(std::format(
              "{} is the active theme; the editor shows it once the working copy is discarded or this panel closes.",
              active
            ));
        } else {
            succeed(std::format("The editor shows {} now.", active));
        }
        return core::result<void>::success();
    }

    core::result<void> theme_editor_panel::duplicate(editor_context &context, std::string_view name) {
        CONJURE_TRY(require_no_unsaved_copy());
        const theme_entry *entry = context.themes().find(name);
        if (entry == nullptr) {
            const core::error error(core::error_code::NOT_FOUND, std::format("There is no theme named '{}'.", name));
            fail(error);
            return error;
        }
        if (!entry->parsed) {
            const core::error error = invalid_argument(std::format("'{}' is no theme file that can be read.", name));
            fail(error);
            return error;
        }
        theme copy = entry->value;
        copy.name = copy_name(context.themes(), entry->value.name.empty() ? entry->name : entry->value.name);
        mSelected = entry->name;
        mSelectedFile = entry->fileName;
        mWorkingSource = entry->name;
        mEditedTheme.clear();
        set_working(context, std::move(copy), true, true);
        succeed(std::format("A copy of {}: Save keeps it as a user theme.", entry->name));
        return core::result<void>::success();
    }

    core::result<void> theme_editor_panel::start_editing(editor_context &context, std::string_view name) {
        CONJURE_TRY(require_no_unsaved_copy());
        const theme_entry *entry = context.themes().find(name);
        if (entry != nullptr && entry->builtIn) {
            // Built-in themes are read-only: editing one edits a copy.
            return duplicate(context, name);
        }
        if (entry == nullptr) {
            const core::error error(core::error_code::NOT_FOUND, std::format("There is no theme named '{}'.", name));
            fail(error);
            return error;
        }
        if (!entry->parsed) {
            const core::error error = invalid_argument(std::format("'{}' is no theme file that can be read.", name));
            fail(error);
            return error;
        }
        theme copy = entry->value;
        if (copy.name.empty()) {
            copy.name = entry->name;
        }
        mSelected = entry->name;
        mSelectedFile = entry->fileName;
        mWorkingSource = entry->name;
        mEditedTheme = entry->name;
        set_working(context, std::move(copy), true, false);
        succeed(std::string("Save replaces the theme's file."));
        return core::result<void>::success();
    }

    core::result<void> theme_editor_panel::edit(editor_context &context, theme value) {
        if (!mWorking.has_value()) {
            if (mSelected.empty()) {
                mSelected = context.themes().active().name;
            }
            // start_editing finds the theme by name, which would edit the other entry and let Save replace its file.
            CONJURE_TRY(refuse_shadowed_selection(context));
            CONJURE_TRY(start_editing(context, mSelected));
            // A built-in became a copy under a new name: the edit keeps that name unless it changed the name itself.
            const theme_entry *source = context.themes().find(mSelected);
            if (source != nullptr && source->builtIn && value.name == source->value.name) {
                value.name = mWorking->name;
            }
        }
        set_working(context, std::move(value), false, true);
        return core::result<void>::success();
    }

    core::result<std::string> theme_editor_panel::save(editor_context &context) {
        if (!mWorking.has_value()) {
            const core::error error(core::error_code::INVALID_STATE, "There is no working copy to save.");
            fail(error);
            return error;
        }
        // editor.theme.save replaces the user theme of the copy's name: only the one the copy edits may be replaced.
        const theme_entry *existing = context.themes().find(mWorking->name);
        if (existing != nullptr && !existing->builtIn && !core::str::iequals(existing->name, mEditedTheme)) {
            const core::error error(
              core::error_code::ALREADY_EXISTS,
              std::format("A user theme named {0} exists: choose another name, or Edit {0}.", existing->name)
            );
            fail(error);
            return error;
        }
        const core::result<core::json::document> ran = support::run_command(
          context,
          "editor.theme.save",
          core::json::object({{"theme", theme_to_json(*mWorking)}})
        );
        if (!ran.has_value()) {
            fail(ran.get_error());
            return ran.get_error();
        }
        const std::string name = std::string(ran.value().root()["name"].as_string(mWorking->name));
        mUnsaved = false;
        mEditedTheme = name;
        mWorkingSource = name;
        mSelected = name;
        const theme_entry *saved = context.themes().find(name);
        mSelectedFile = saved != nullptr ? saved->fileName : std::string();
        succeed(std::format("Saved {} ({}).", name, ran.value().root()["file"].as_string("")));
        return name;
    }

    void theme_editor_panel::discard(editor_context &context) {
        mWorking.reset();
        mPreviewed.reset();
        mProblems.clear();
        mUnsaved = false;
        mWorkingSource.clear();
        mEditedTheme.clear();
        refresh_preview(context);
    }

    core::result<void> theme_editor_panel::remove(editor_context &context, std::string_view name) {
        const std::string deleted = std::string(name);
        const core::result<core::json::document> ran = support::run_command(
          context,
          "editor.theme.delete",
          core::json::object({{"name", std::string_view(deleted)}})
        );
        if (!ran.has_value()) {
            fail(ran.get_error());
            return ran.get_error();
        }
        if (mWorking.has_value() && core::str::iequals(mWorking->name, deleted)) {
            // The copy outlives its file: Save writes it again.
            mUnsaved = true;
        }
        if (mWorking.has_value() && core::str::iequals(mEditedTheme, deleted)) {
            // Its file is gone: Save writes the copy as a new theme.
            mEditedTheme.clear();
        }
        if (core::str::iequals(mSelected, deleted)) {
            const theme_entry *active = context.themes().find(context.themes().active().name);
            mSelected = context.themes().active().name;
            mSelectedFile = active != nullptr ? active->fileName : std::string();
        }
        succeed(std::format("Deleted {}.", deleted));
        return core::result<void>::success();
    }

    core::result<std::string> theme_editor_panel::import_file(editor_context &context, std::string_view path) {
        const core::result<std::filesystem::path> resolved = typed_path(path);
        if (!resolved.has_value()) {
            fail(resolved.get_error());
            return resolved.get_error();
        }
        const std::filesystem::path &file = resolved.value();
        core::vfs::native_file_system folder(file.parent_path(), true);
        const core::result<std::string> text = folder.read_text_file(support::utf8_from_path(file.filename()));
        if (!text.has_value()) {
            const bool missing = text.get_error().is(core::error_code::NOT_FOUND);
            const core::error error(
              missing ? core::error_code::NOT_FOUND : core::error_code::IO_FAILURE,
              std::format("{} could not be read: {}", support::utf8_from_path(file), text.get_error().message())
            );
            fail(error);
            return error;
        }
        const theme_parse_result parsed = parse_theme(text.value());
        if (!parsed.ok()) {
            std::string listed = {};
            for (const theme_problem &problem : parsed.problems) {
                listed += listed.empty() ? "" : "; ";
                listed += to_string(problem);
            }
            const core::error error = invalid_argument(
              std::format("{} is no theme file: {}", support::utf8_from_path(file.filename()), listed)
            );
            fail(error);
            return error;
        }
        const theme_entry *existing = context.themes().find(parsed.value.name);
        const bool replaces = existing != nullptr && !existing->builtIn;
        const core::result<core::json::document> ran = support::run_command(
          context,
          "editor.theme.save",
          core::json::object({{"theme", theme_to_json(parsed.value)}})
        );
        if (!ran.has_value()) {
            fail(ran.get_error());
            return ran.get_error();
        }
        const std::string name = std::string(ran.value().root()["name"].as_string(parsed.value.name));
        mSelected = name;
        const theme_entry *imported = context.themes().find(name);
        mSelectedFile = imported != nullptr ? imported->fileName : std::string();
        succeed(std::format("Imported {}{}.", name, replaces ? ", replacing the user theme of that name" : ""));
        return name;
    }

    core::result<std::filesystem::path> theme_editor_panel::export_file(
      editor_context &context,
      std::string_view name,
      std::string_view path
    ) {
        const theme_entry *entry = context.themes().find(name);
        if (entry == nullptr) {
            const core::error error(core::error_code::NOT_FOUND, std::format("There is no theme named '{}'.", name));
            fail(error);
            return error;
        }
        if (!entry->parsed) {
            const core::error error = invalid_argument(std::format("'{}' is no theme file that can be read.", name));
            fail(error);
            return error;
        }
        const core::result<std::filesystem::path> resolved = typed_path(path);
        if (!resolved.has_value()) {
            fail(resolved.get_error());
            return resolved.get_error();
        }
        std::filesystem::path target = resolved.value();
        std::error_code ignored = {};
        if (std::filesystem::is_directory(core::native_path(target), ignored)) {
            target /= theme_file_name(entry->value.name);
        } else if (!std::filesystem::is_directory(core::native_path(target.parent_path()), ignored)) {
            const core::error error(
              core::error_code::NOT_FOUND,
              std::format("The folder {} does not exist.", support::utf8_from_path(target.parent_path()))
            );
            fail(error);
            return error;
        }
        const std::string fileName = support::utf8_from_path(target.filename());
        if (!core::vfs::path_utils::is_portable_name(fileName)) {
            const core::error error = invalid_argument(
              std::format("'{}' is not a file name every system accepts.", fileName)
            );
            fail(error);
            return error;
        }
        const std::string text = serialise_theme(entry->value);
        core::vfs::native_file_system folder(target.parent_path());
        const core::result<void> written = folder.write_file_atomic(fileName, std::as_bytes(std::span(text)));
        if (!written.has_value()) {
            fail(written.get_error());
            return written.get_error();
        }
        succeed(std::format("Exported {} to {}.", entry->value.name, support::utf8_from_path(target)));
        return target;
    }

    const theme_entry *theme_editor_panel::selected_entry(const editor_context &context) const noexcept {
        if (!mSelectedFile.empty()) {
            for (const theme_entry &entry : context.themes().entries()) {
                if (!entry.builtIn && entry.fileName == mSelectedFile) {
                    return &entry;
                }
            }
        }
        return context.themes().find(mSelected);
    }

    bool theme_editor_panel::selection_is_shadowed(const editor_context &context) const noexcept {
        const theme_entry *entry = selected_entry(context);
        return entry != nullptr && context.themes().find(entry->name) != entry;
    }

    std::string theme_editor_panel::copy_name(const theme_library &library, std::string_view name) {
        for (u32 number = 1;; ++number) {
            const std::string suffix = number == 1 ? std::string(" copy") : std::format(" copy {}", number);
            const usize room = MAX_THEME_NAME_LENGTH > suffix.size() ? MAX_THEME_NAME_LENGTH - suffix.size() : 0;
            // A cut name must not end in a space either (a NAME rule): the copy suffix follows it directly.
            const std::string_view base = core::str::trim_right(cut_utf8(name, room));
            std::string candidate = std::string(base) + suffix;
            if (library.find(candidate) == nullptr) {
                return candidate;
            }
        }
    }

    void theme_editor_panel::change_fill_kind(theme_fill &fill, theme_fill_kind kind) {
        if (kind == fill.kind) {
            return;
        }
        if (kind == theme_fill_kind::FLAT) {
            if (!fill.stops.empty()) {
                fill.colour = fill.stops.front().colour;
            }
            fill.stops.clear();
        } else if (fill.kind == theme_fill_kind::FLAT || fill.stops.size() < MIN_GRADIENT_STOPS) {
            fill.stops = {theme_gradient_stop{fill.colour, 0.0f}, theme_gradient_stop{fill.colour, 1.0f}};
        }
        const usize limit = kind == theme_fill_kind::RADIAL ? MAX_RADIAL_STOPS : MAX_LINEAR_STOPS;
        while (fill.stops.size() > limit) {
            fill.stops.erase(fill.stops.end() - 2);
        }
        // The members of the other kinds go back to their defaults, as parse_theme gives them, so the copy compares
        // equal to the file Save writes from it.
        const theme_fill defaults = {};
        fill.kind = kind;
        fill.colour = kind == theme_fill_kind::FLAT ? fill.colour : defaults.colour;
        fill.angle = kind == theme_fill_kind::LINEAR ? fill.angle : defaults.angle;
        fill.centre = kind == theme_fill_kind::RADIAL ? fill.centre : defaults.centre;
    }

    bool theme_editor_panel::add_fill_stop(theme_fill &fill) {
        const usize limit = fill.kind == theme_fill_kind::RADIAL ? MAX_RADIAL_STOPS : MAX_LINEAR_STOPS;
        const usize stops = fill.stops.size();
        if (fill.kind == theme_fill_kind::FLAT || stops < MIN_GRADIENT_STOPS || stops >= limit) {
            return false;
        }
        // Between the last two stops, in their mixed colour: the gradient looks the same until it is edited.
        const theme_gradient_stop &last = fill.stops.back();
        const theme_gradient_stop &before = fill.stops[fill.stops.size() - 2];
        theme_gradient_stop added = {};
        added.colour = mix_theme_colours(before.colour, last.colour, 0.5f);
        added.position = (before.position + last.position) * 0.5f;
        fill.stops.insert(fill.stops.end() - 1, added);
        return true;
    }

    bool theme_editor_panel::remove_fill_stop(theme_fill &fill, usize index) {
        if (index >= fill.stops.size() || fill.stops.size() <= MIN_GRADIENT_STOPS) {
            return false;
        }
        fill.stops.erase(fill.stops.begin() + static_cast<std::ptrdiff_t>(index));
        return true;
    }

    bool theme_editor_panel::role_may_be_translucent(std::string_view role) noexcept {
        return std::find(TRANSLUCENT_ROLES.begin(), TRANSLUCENT_ROLES.end(), role) != TRANSLUCENT_ROLES.end();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    core::result<void> theme_editor_panel::require_no_unsaved_copy() {
        if (!mWorking.has_value() || !mUnsaved) {
            return core::result<void>::success();
        }
        const core::error error(
          core::error_code::INVALID_STATE,
          std::format("Save or Discard the changes to {} first.", mWorking->name)
        );
        fail(error);
        return error;
    }

    core::result<void> theme_editor_panel::refuse_shadowed_selection(const editor_context &context) {
        if (!selection_is_shadowed(context)) {
            return core::result<void>::success();
        }
        const core::error error(
          core::error_code::INVALID_STATE,
          std::format("Nothing was done. {}", shadowed_hint(*selected_entry(context)))
        );
        fail(error);
        return error;
    }

    void theme_editor_panel::set_working(editor_context &context, theme value, bool fresh, bool unsaved) {
        mWorking = std::move(value);
        mProblems = validate_theme(*mWorking);
        if (fresh) {
            // A new copy previews nothing of the last one; one that breaks a rule waits for its first valid version.
            mPreviewed.reset();
        }
        if (mProblems.empty()) {
            mPreviewed = mWorking;
        }
        mUnsaved = unsaved;
        refresh_preview(context);
    }

    void theme_editor_panel::refresh_preview(editor_context &context) {
        theme_applier *applier = support::theme_applier_of(context);
        if (applier == nullptr) {
            mPreviewSet = false;
            return;
        }
        const bool wanted = is_open() && mWorking.has_value() && mPreviewed.has_value();
        if (!wanted) {
            if (mPreviewSet) {
                applier->clear_preview();
                mPreviewSet = false;
            }
            return;
        }
        // Only a change starts a new application: set_preview applies the style again each time.
        if (!mPreviewSet || !applier->preview().has_value() || *applier->preview() != *mPreviewed) {
            applier->set_preview(*mPreviewed);
            mPreviewSet = true;
        }
    }

    void theme_editor_panel::fail(const core::error &error) {
        mProblem = error.message();
        mMessage.clear();
    }

    void theme_editor_panel::succeed(std::string message) {
        mMessage = std::move(message);
        mProblem.clear();
    }

    /*---------------------------------------------------------------*/
    // Drawing

    void theme_editor_panel::draw_actions(editor_context &context) {
        kit::toolbar_strip strip(THEME_EDITOR_PANEL_STRIP_KEY, kit::strip_size::TOOL);
        const theme_entry *entry = selected_entry(context);
        // Copied: an action may rescan the library, which owns the entry.
        const std::string name = entry != nullptr ? entry->name : std::string();
        const std::string fileName = entry != nullptr ? entry->fileName : std::string();
        // The commands act by name: on an entry another one shadows they would act on that other one.
        const bool shadowed = selection_is_shadowed(context);
        const bool keepsCopy = mWorking.has_value() && mUnsaved;
        constexpr std::string_view KEEPS_COPY_HINT = "Save or Discard the working copy first.";
        {
            const bool active = entry != nullptr && core::str::iequals(name, context.themes().active().name);
            const kit::disabled_scope off(entry == nullptr || shadowed || !entry->valid() || active);
            if (kit::button(SET_ACTIVE_KEY, {.label = "Set active", .height = kit::control_height::TINY})) {
                (void) set_active(context, name);
            }
            (void) kit::tooltip(active ? "The editor's theme already" : "Makes this the editor's theme from now on");
        }
        {
            const kit::disabled_scope off(entry == nullptr || shadowed || !entry->parsed || keepsCopy);
            // A built-in is read-only: editing it is duplicating it, so it has the one button.
            if (entry != nullptr && !entry->builtIn) {
                if (kit::button(EDIT_KEY, {.label = "Edit", .height = kit::control_height::TINY})) {
                    (void) start_editing(context, name);
                }
                (void) kit::tooltip(keepsCopy ? KEEPS_COPY_HINT : "Changes this theme: Save replaces its file");
            }
            if (kit::button(DUPLICATE_KEY, {.label = "Duplicate", .height = kit::control_height::TINY})) {
                (void) duplicate(context, name);
            }
            (void) kit::tooltip(keepsCopy ? KEEPS_COPY_HINT : "Makes a copy under a new name to change");
        }
        {
            const bool builtIn = entry != nullptr && entry->builtIn;
            const kit::disabled_scope off(entry == nullptr || shadowed || builtIn);
            const kit::button_props props = {
              .label = "Delete",
              .emphasis = kit::tone::ERR,
              .height = kit::control_height::TINY,
            };
            if (kit::button(DELETE_KEY, props)) {
                mPendingDelete = name;
                mPendingDeleteFile = fileName;
                mOpenDelete = true;
            }
            (void) kit::tooltip(
              builtIn ? "Built-in themes cannot be deleted" : "Deletes this theme's file, asking first"
            );
        }
        if (!mWorking.has_value()) {
            return;
        }
        // The working copy's own actions, at the row's end.
        (void) strip.spacer();
        if (kit::button(DISCARD_KEY, {.label = "Discard", .height = kit::control_height::TINY})) {
            discard(context);
            return;
        }
        (void) kit::tooltip("Drops the working copy and its changes");
        {
            const kit::disabled_scope off(!mProblems.empty());
            const kit::button_props props = {
              .label = "Save",
              .look = mUnsaved ? kit::button_look::PRIMARY : kit::button_look::FRAMED,
              .height = kit::control_height::TINY,
            };
            if (kit::button(SAVE_KEY, props)) {
                (void) save(context);
            }
            (void) kit::tooltip(
              mProblems.empty() ? "Saves the working copy under its name" :
                                  "Fix the problems first: a theme that breaks a rule is not saved"
            );
        }
    }

    void theme_editor_panel::draw_list(editor_context &context) {
        const std::span<const theme_entry> entries = context.themes().entries();
        const kit::token_set &tokens = kit::require_kit().tokens();
        // At most LIST_ROWS rows before it scrolls, and a row of room under them (where a drop would go in a tree).
        const usize shown = std::min(entries.size(), LIST_ROWS) + 1;
        const f32 height = static_cast<f32>(shown) * tokens.px(kit::metric::ROW);
        const theme_entry *selectedEntry = selected_entry(context);
        usize selectedRow = kit::NO_VIEW_ROW;
        mHints.resize(entries.size());
        for (usize index = 0; index < entries.size(); ++index) {
            mHints[index].clear();
            for (const theme_problem &problem : entries[index].problems) {
                mHints[index] += mHints[index].empty() ? "" : "\n";
                mHints[index] += to_string(problem);
            }
            if (&entries[index] == selectedEntry) {
                selectedRow = index;
            }
        }
        const std::string &active = context.themes().active().name;
        // Its right edge PAD_CONTROL in, as the grid's rows keep: the body's overlay scrollbar lies on the body's right
        // edge, where the list's child window would take its pointer and the list's own bar would lie too.
        const f32 inset = tokens.px(kit::metric::PAD_CONTROL);
        kit::tree_view list(LIST_KEY, {.rows = entries.size(), .size = math::vec2(-inset, height)});
        if (selectedRow != mShownRow && selectedRow != kit::NO_VIEW_ROW) {
            // A selection made elsewhere (a Duplicate's source, an import) shows in the list.
            list.reveal(selectedRow);
        }
        mShownRow = selectedRow;
        while (list.step()) {
            for (usize index = list.first(); index < list.last(); ++index) {
                const theme_entry &entry = entries[index];
                const bool isActive = core::str::iequals(entry.name, active);
                std::string_view count = {};
                if (entry.builtIn) {
                    count = isActive ? "built-in, active" : "built-in";
                } else if (isActive) {
                    count = "active";
                }
                // One entry is selected, not every entry of its name: two files may name one theme.
                kit::tree_row row = {};
                row.name = entry.name;
                row.badge = entry.valid() ? std::string_view() : std::string_view("cannot be applied");
                row.count = count;
                row.hint = mHints[index];
                row.badgeTone = kit::tone::ERR;
                row.drops = kit::tree_drop_flags::NONE;
                row.selected = index == selectedRow;
                row.draggable = false;
                list.row(index, row);
            }
        }
        const std::optional<kit::tree_select> &chosen = list.events().select;
        if (chosen.has_value() && chosen->mode != kit::select_mode::CLEAR && chosen->row < entries.size()) {
            // Copied first: select() may drop the working copy, and the entry belongs to the library.
            const std::string name = entries[chosen->row].name;
            const std::string fileName = entries[chosen->row].fileName;
            select(context, name, fileName);
        }
    }

    void theme_editor_panel::draw_status(editor_context &context, kit::property_section &section) {
        const theme_entry *entry = selected_entry(context);
        // What the last action did, or why it failed.
        status_line(section, mMessage, kit::colour_token::MUTED);
        status_line(section, mProblem, kit::colour_token::ERR);
        if (mWorking.has_value()) {
            const std::string editing = std::format(
              "Editing {}{}",
              mWorking->name,
              mUnsaved ? ", unsaved changes" : ""
            );
            status_line(section, editing, kit::colour_token::BODY_TEXT);
            // Only once the user selected another theme than the copy's: right after a Duplicate the source stays
            // selected, and nothing is asked of the user yet.
            const bool elsewhere = !core::str::iequals(mSelected, mWorkingSource) &&
              !core::str::iequals(mSelected, mWorking->name);
            if (mUnsaved && elsewhere) {
                constexpr std::string_view ELSEWHERE = "Save or Discard the changes to edit another theme.";
                status_line(section, ELSEWHERE, kit::colour_token::MUTED);
            }
        } else if (entry != nullptr && entry->builtIn) {
            status_line(
              section,
              "Built-in themes are read-only: changing a value edits a copy.",
              kit::colour_token::MUTED
            );
        }
        if (entry == nullptr) {
            return;
        }
        if (selection_is_shadowed(context)) {
            status_line(section, shadowed_hint(*entry), kit::colour_token::MUTED);
        }
        for (const theme_problem &problem : entry->problems) {
            status_line(section, to_string(problem), kit::colour_token::ERR);
        }
        if (!mProblems.empty()) {
            status_line(
              section,
              "The preview keeps the last version without problems until these are fixed:",
              kit::colour_token::MUTED
            );
            for (const theme_problem &problem : mProblems) {
                status_line(section, to_string(problem), kit::colour_token::ERR);
            }
        }
    }

    void theme_editor_panel::draw_files(editor_context &context, kit::property_grid &grid) {
        kit::property_section section(grid, FILES_SECTION, {.title = "Files"});
        if (!section.open()) {
            return;
        }
        if (path_row(
              section,
              "import_row",
              "Import",
              IMPORT_PATH_KEY,
              kit::path_kind::OPEN_FILE,
              mImportPath,
              "Theme file to import (full path)",
              IMPORT_KEY,
              "Import",
              true
            )) {
            (void) import_file(context, mImportPath);
        }
        (void) kit::tooltip("Reads the theme file and saves it as a user theme");
        // Export finds the theme by name: of a shadowed entry it would write the other file's theme.
        if (path_row(
              section,
              "export_row",
              "Export",
              EXPORT_PATH_KEY,
              kit::path_kind::PICK_FOLDER,
              mExportPath,
              "Folder or file to export to (full path)",
              EXPORT_KEY,
              "Export",
              !selection_is_shadowed(context)
            ) && refuse_shadowed_selection(context).has_value()) {
            (void) export_file(context, mSelected, mExportPath);
        }
        (void) kit::tooltip("Writes the selected theme's file there (a folder takes the theme's file name)");
    }

    void theme_editor_panel::draw_values(editor_context &context, kit::property_grid &grid) {
        // The fields show the working copy, or the selected entry until a change makes the copy. A shadowed entry
        // shows its own values, read-only: a change would edit the theme its name finds, another file.
        const theme_entry *entry = selected_entry(context);
        const bool readOnly = !mWorking.has_value() && selection_is_shadowed(context);
        const bool shows = mWorking.has_value() || (entry != nullptr && entry->parsed);
        theme value = mWorking.has_value() ? *mWorking : (shows ? entry->value : theme());
        if (!mWorking.has_value() && shows && value.name.empty()) {
            value.name = entry->name;
        }
        const std::span<const theme_problem> problems = mProblems;
        bool changed = false;
        {
            kit::property_section section(grid, THEME_SECTION, {.title = "Theme"});
            if (section.open()) {
                draw_status(context, section);
                if (!shows) {
                    status_line(section, "Select a theme to see its values.", kit::colour_token::MUTED);
                } else {
                    {
                        const kit::disabled_scope off(readOnly);
                        const kit::property_row row(section, NAME_KEY, {.label = "Name"});
                        std::string name = value.name;
                        const kit::text_field_props props = {.marks = marks_of(problems, "name")};
                        // Written when the edit commits, so a name typed half-way is never the copy's.
                        if (kit::text_field(NAME_KEY, name, props, row.line(0)).committed) {
                            value.name = std::move(name);
                            changed = true;
                        }
                    }
                    // The file of what the fields show: the copy's (the user theme Save replaces, none yet for a new
                    // theme), or the selected entry's.
                    std::string_view origin = {};
                    bool sentence = false;
                    if (mWorking.has_value()) {
                        const theme_library &library = context.themes();
                        const theme_entry *edited = mEditedTheme.empty() ? nullptr : library.find(mEditedTheme);
                        sentence = edited == nullptr;
                        origin = edited != nullptr ? std::string_view(edited->fileName) : "Not saved yet";
                    } else if (entry != nullptr) {
                        sentence = entry->builtIn;
                        origin = entry->builtIn ? std::string_view("Built-in, read-only") : entry->fileName;
                    }
                    const kit::property_row row(section, "file", {.label = "File"});
                    const kit::label_props file = {
                      .text = origin,
                      .role = sentence ? kit::type_role::BODY : kit::type_role::MONO,
                      .colour = kit::colour_token::MUTED,
                    };
                    kit::label(file, row.line(0));
                }
            }
        }
        draw_files(context, grid);
        if (!shows) {
            return;
        }
        // The colour roles and the chrome's members read as words, their file keys in their tooltips (3.16.12).
        {
            // A read-only entry's sections still open and close; their fields are disabled.
            kit::property_section section(grid, COLOURS_SECTION, {.title = "Colours"});
            if (section.open()) {
                const kit::disabled_scope off(readOnly);
                for (const theme_colour_role &role : theme_colour_roles()) {
                    const std::string path = std::format("colours.{}", role.name);
                    const bool alpha = role_may_be_translucent(role.name);
                    const file_row naming = file_row_of(role.name, path);
                    changed = colour_row(
                      context,
                      section,
                      role.name,
                      "role",
                      naming.label,
                      naming.hint,
                      value.colours.*(role.member),
                      alpha,
                      marks_of(problems, path)
                    ) || changed;
                }
            }
        }
        {
            kit::property_section section(grid, CHROME_SECTION, {.title = "Chrome"});
            if (section.open()) {
                const kit::disabled_scope off(readOnly);
                const std::array<std::pair<std::string_view, theme_fill *>, 4> fills = {
                    std::pair<std::string_view, theme_fill *>{"title", &value.chrome.title},
                    std::pair<std::string_view, theme_fill *>{"toolbar", &value.chrome.toolbar},
                    std::pair<std::string_view, theme_fill *>{"status", &value.chrome.status},
                    std::pair<std::string_view, theme_fill *>{"viewportBackdrop", &value.chrome.viewportBackdrop},
                };
                for (const auto &[name, fill] : fills) {
                    const std::string path = std::format("chrome.{}", name);
                    // The status colours are read by the contrast rule against the status text: they stay opaque.
                    const bool status = name == "status";
                    const file_row naming = file_row_of(name, path);
                    changed = fill_rows(context, section, name, naming, path, *fill, !status, problems) || changed;
                    if (status) {
                        const file_row text = file_row_of("statusText", "chrome.status.text");
                        changed = colour_row(
                          context,
                          section,
                          "status_text",
                          THEME_EDITOR_PANEL_VALUE_KEY,
                          text.label,
                          text.hint,
                          value.chrome.statusText,
                          false,
                          marks_of(problems, "chrome.status.text")
                        ) || changed;
                    }
                }
                const file_row gridNaming = file_row_of("grid", "chrome.grid");
                changed = colour_row(
                  context,
                  section,
                  "grid",
                  THEME_EDITOR_PANEL_VALUE_KEY,
                  gridNaming.label,
                  gridNaming.hint,
                  value.chrome.grid,
                  true,
                  marks_of(problems, "chrome.grid")
                ) || changed;
                const file_row majorNaming = file_row_of("gridMajor", "chrome.gridMajor");
                changed = colour_row(
                  context,
                  section,
                  "grid_major",
                  THEME_EDITOR_PANEL_VALUE_KEY,
                  majorNaming.label,
                  majorNaming.hint,
                  value.chrome.gridMajor,
                  true,
                  marks_of(problems, "chrome.gridMajor")
                ) || changed;
            }
        }
        {
            kit::property_section section(grid, FONTS_SECTION, {.title = "Fonts"});
            if (section.open()) {
                {
                    const kit::disabled_scope off(readOnly);
                    // The families are written when their edits commit, so typing one does not reload the fonts per
                    // letter.
                    {
                        const kit::property_row row(section, "ui", {.label = "UI font"});
                        std::string family = value.fonts.ui;
                        const kit::text_field_props props = {.marks = marks_of(problems, "fonts.ui")};
                        if (kit::text_field(THEME_EDITOR_PANEL_VALUE_KEY, family, props, row.line(0)).committed) {
                            value.fonts.ui = std::move(family);
                            changed = true;
                        }
                    }
                    {
                        const kit::property_row row(section, "mono", {.label = "Code font"});
                        std::string family = value.fonts.mono;
                        const kit::text_field_props props = {.marks = marks_of(problems, "fonts.mono")};
                        if (kit::text_field(THEME_EDITOR_PANEL_VALUE_KEY, family, props, row.line(0)).committed) {
                            value.fonts.mono = std::move(family);
                            changed = true;
                        }
                    }
                    {
                        const kit::property_row row(section, "size", {.label = "Size"});
                        const i32 before = static_cast<i32>(std::lround(value.fonts.size));
                        i32 size = before;
                        const kit::number_field_props props = {
                          .speed = FONT_SIZE_SPEED,
                          .marks = marks_of(problems, "fonts.size"),
                          .unit = "px",
                        };
                        (void) kit::number_field(THEME_EDITOR_PANEL_VALUE_KEY, size, props, row.line(0));
                        if (size != before) {
                            value.fonts.size = static_cast<f32>(size);
                            changed = true;
                        }
                    }
                }
                // Reloading the fonts acts on no theme: it stays available beside a read-only entry.
                const kit::property_row row(section, "font_files", {.label = "Font files"});
                if (kit::button(RELOAD_FONTS_KEY, {.label = "Reload", .height = kit::control_height::TINY})) {
                    if (theme_applier *applier = support::theme_applier_of(context); applier != nullptr) {
                        applier->reload_fonts();
                    }
                }
                (void) kit::tooltip(RELOAD_FONTS_HINT);
            }
        }
        {
            kit::property_section section(grid, METRICS_SECTION, {.title = "Metrics"});
            if (section.open()) {
                const kit::disabled_scope off(readOnly);
                {
                    const kit::property_row row(section, "rounding", {.label = "Rounding"});
                    const kit::number_field_props props = {
                      .speed = ROUNDING_SPEED,
                      .minimum = 0.0,
                      .maximum = static_cast<f64>(MAX_ROUNDING),
                      .marks = marks_of(problems, "metrics.rounding"),
                      .unit = "px",
                    };
                    f32 &rounding = value.metrics.rounding;
                    const f32 before = rounding;
                    (void) kit::number_field(THEME_EDITOR_PANEL_VALUE_KEY, rounding, props, row.line(0));
                    changed = changed || differs(rounding, before);
                }
                {
                    const kit::property_row row(section, "density", {.label = "Density"});
                    usize density = static_cast<usize>(value.metrics.density);
                    const kit::enum_field_props props = {
                      .names = DENSITIES,
                      .marks = marks_of(problems, "metrics.density"),
                    };
                    const bool chosen =
                      kit::enum_field(THEME_EDITOR_PANEL_VALUE_KEY, density, props, row.line(0)).committed;
                    if (chosen && density < DENSITIES.size()) {
                        value.metrics.density = static_cast<theme_density>(density);
                        changed = true;
                    }
                }
            }
        }
        if (changed) {
            (void) edit(context, std::move(value));
        }
    }

    void theme_editor_panel::draw_delete_confirmation(editor_context &context) {
        if (mOpenDelete) {
            kit::open_popup(DELETE_DIALOG_KEY);
            mOpenDelete = false;
        }
        kit::modal_dialog dialog(DELETE_DIALOG_KEY, {.title = "Delete theme"});
        if (!dialog.open()) {
            return;
        }
        support::paragraph(
          std::format("Delete the theme {} ({})? Its file is deleted.", mPendingDelete, mPendingDeleteFile),
          kit::type_role::BODY,
          kit::colour_token::BODY_TEXT
        );
        // Destructive: only a press of the button deletes, never an Enter meant to dismiss the dialog.
        const kit::dialog_buttons buttons = {.confirm = "Delete", .cancel = "Cancel", .destructive = true};
        switch (dialog.buttons(buttons)) {
            case kit::dialog_choice::CONFIRM: {
                // editor.theme.delete finds the theme by name: only while that still finds the file asked about.
                const theme_entry *target = context.themes().find(mPendingDelete);
                if (target != nullptr && target->fileName == mPendingDeleteFile) {
                    (void) remove(context, mPendingDelete);
                } else {
                    const std::string why = std::format(
                      "{} is no longer the theme named {}: nothing was deleted.",
                      mPendingDeleteFile,
                      mPendingDelete
                    );
                    fail(core::error(core::error_code::INVALID_STATE, why));
                }
                mPendingDelete.clear();
                mPendingDeleteFile.clear();
                dialog.close();
                break;
            }
            case kit::dialog_choice::CANCEL:
                mPendingDelete.clear();
                mPendingDeleteFile.clear();
                dialog.close();
                break;
            case kit::dialog_choice::ALTERNATIVE:
            case kit::dialog_choice::NONE:
            default:
                break;
        }
    }
}
