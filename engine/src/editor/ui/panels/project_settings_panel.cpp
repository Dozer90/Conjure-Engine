#include "conjure/editor/ui/panels/project_settings_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/json/value.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // Top-level members of project.json shown but not edited: the versions are the file's and the engine's,
        // the editor's file system is mounted on the two roots while the project is open, and "cooked" marks an
        // exported build.
        constexpr std::array<std::string_view, 5> READ_ONLY_MEMBERS = {
            "schema_version", "engine_version", "assets_root", "cooked_root", "cooked",
        };

        // Opaque per-module sections are the modules' business: shown, never edited here.
        constexpr std::string_view EXTENSIONS_SECTION = "extensions";

        constexpr std::string_view FOLDER_KEY = "folder";
        constexpr std::string_view APPLY_NOTE = "Saved to project.json at once; most settings apply when the project "
                                                "opens next.";

        // What an empty section (no member, no layer name) and an empty list say, one way for every one of them: a
        // value in the values column (an empty section's row has no label).
        constexpr std::string_view EMPTY_TEXT = "None";
        constexpr std::string_view EMPTY_ROW_KEY = "#none";

        // A read-only flag, as the Profiler's read: an editable one is a checkbox.
        constexpr std::string_view YES_TEXT = "Yes";
        constexpr std::string_view NO_TEXT = "No";

        // A number field's drag: whole steps for an integer, hundredths for a float.
        constexpr f64 INTEGER_SPEED = 1.0;
        constexpr f64 FLOAT_SPEED = 0.01;

        /// <summary>
        /// The spellings a string setting accepts, when it names one of the engine's choices, and the name each shows
        /// as (the file's id, "framework-dependent", is no name a person reads).
        /// </summary>
        struct choice_list {
            std::array<std::string_view, 4> options = {};
            std::array<std::string_view, 4> labels = {};
            usize count = 0;

            [[nodiscard]] std::span<const std::string_view> names() const noexcept {
                return std::span<const std::string_view>(options.data(), count);
            }

            [[nodiscard]] std::span<const std::string_view> shown() const noexcept {
                return std::span<const std::string_view>(labels.data(), count);
            }
        };

        [[nodiscard]] choice_list choices_of(std::string_view section, std::string_view key) noexcept {
            choice_list choices = {};
            if (section == "rendering" && key == "backend") {
                choices.options = {
                    engine::to_string(engine::rhi_backend_choice::AUTO),
                    engine::to_string(engine::rhi_backend_choice::D3D12),
                    engine::to_string(engine::rhi_backend_choice::VULKAN),
                    engine::to_string(engine::rhi_backend_choice::NULL_DEVICE),
                };
                choices.labels = {"Auto", "D3D12", "Vulkan", "Null device"};
                choices.count = 4;
            } else if (section == "audio" && key == "backend") {
                choices.options = {
                    engine::to_string(engine::audio_backend_choice::AUTO),
                    engine::to_string(engine::audio_backend_choice::MINIAUDIO),
                    engine::to_string(engine::audio_backend_choice::NULL_DEVICE),
                };
                choices.labels = {"Auto", "miniaudio", "Null device"};
                choices.count = 3;
            } else if (section == "scripting" && key == "export_mode") {
                choices.options = {
                    engine::to_string(engine::script_export_mode::FRAMEWORK_DEPENDENT),
                    engine::to_string(engine::script_export_mode::SELF_CONTAINED),
                };
                choices.labels = {"Framework-dependent", "Self-contained"};
                choices.count = 2;
            }
            return choices;
        }

        /// <summary>
        /// The unit a number setting is in, shown after its value at rest by the unit rule (3.16.12: "343 m/s",
        /// "1600 px", "48000 Hz"); empty for one without a unit (the Doppler factor, a gain, a count, a fraction) or
        /// whose label names it already (time's "... seconds", "Fixed Hz", "Temp allocator bytes"). Every number of the
        /// project file the panel shows is one or the other; a vector's components show none (the gravity's m/s2).
        /// </summary>
        [[nodiscard]] std::string_view unit_of(std::string_view section, std::string_view key) noexcept {
            if (section == "audio" && key == "speed_of_sound") {
                return "m/s";
            }
            if (section == "audio" && key == "sample_rate") {
                return "Hz";
            }
            if (section == "window" && (key == "width" || key == "height")) {
                return "px";
            }
            // The physics section keeps every key physics_settings knows, when the file has it.
            if (section == "physics" && key == "point_velocity_sleep_threshold") {
                return "m/s";
            }
            if (section == "physics" && (key == "speculative_contact_distance" || key == "penetration_slop")) {
                return "m";
            }
            return {};
        }

        [[nodiscard]] bool is_vector3(const core::json::value &item) noexcept {
            return item.is_array() && item.size() == 3 && item[0].is_number() && item[1].is_number() &&
              item[2].is_number();
        }

        /// <summary>
        /// Numbers compare by value (the file writes 1600 as an unsigned integer, a field edits it as a signed
        /// one), everything else as JSON.
        /// </summary>
        [[nodiscard]] bool same_value(const core::json::value &stored, const core::json::value &edited) {
            if (!stored.is_valid()) {
                return false;
            }
            if (stored.is_number() && edited.is_number()) {
                return stored.as_f64() == edited.as_f64();
            }
            return stored == edited;
        }

        /// <summary>
        /// A read-only value as one line: strings as they are, a flag Yes or No, lists joined with commas, an empty
        /// list EMPTY_TEXT, the rest as JSON.
        /// </summary>
        [[nodiscard]] std::string display_text(const core::json::value &item) {
            if (item.is_string()) {
                return std::string(item.as_string());
            }
            if (item.is_bool()) {
                return std::string(item.as_bool() ? YES_TEXT : NO_TEXT);
            }
            if (item.is_array() && item.size() == 0) {
                return std::string(EMPTY_TEXT);
            }
            const bool strings = item.is_array() && std::all_of(item.begin(), item.end(), [](
              const core::json::value &entry
            ) {
                return entry.is_string();
            });
            if (strings) {
                std::string joined = {};
                for (const core::json::value entry : item) {
                    if (!joined.empty()) {
                        joined += ", ";
                    }
                    joined += entry.as_string();
                }
                return joined;
            }
            return core::json::document::from_value(item).to_string();
        }

        [[nodiscard]] bool is_read_only_member(std::string_view key) noexcept {
            return std::find(READ_ONLY_MEMBERS.begin(), READ_ONLY_MEMBERS.end(), key) != READ_ONLY_MEMBERS.end();
        }

        /// <summary>
        /// Where a member is in project.json, as its row's tooltip names it: "window.width", or "startup_scene" for a
        /// top-level member.
        /// </summary>
        [[nodiscard]] std::string file_key(std::string_view section, std::string_view key) {
            if (section.empty()) {
                return std::string(key);
            }
            return std::format("{}.{}", section, key);
        }

        /// <summary>
        /// The width of the widest label the rows draw (BODY: the folder's, every top-level member's and every member
        /// of a settings object; a list's numbered rows are shorter), in pixels at 100 % as
        /// kit::property_grid_props::labelWidth takes it, so the kit's rounding of it at its scale never cuts it.
        /// </summary>
        [[nodiscard]] f32 widest_label(const core::json::value &root, const kit::kit_context &kit) {
            const kit::text_metrics &metrics = kit.metrics();
            f32 widest = metrics.measure(kit::type_role::BODY, display::field_title(FOLDER_KEY)).x;
            const auto measure = [&](std::string_view key) {
                widest = std::max(widest, metrics.measure(kit::type_role::BODY, display::field_title(key)).x);
            };
            for (const auto [key, item] : root.members()) {
                if (item.is_object()) {
                    for (const auto [member, value] : item.members()) {
                        (void) value;
                        measure(member);
                    }
                } else if (!item.is_array()) {
                    measure(key);
                }
            }
            // Half a pixel more, so the slot the kit rounds (labelWidth x scale to whole pixels) holds the label.
            const f32 scale = kit.tokens().scale;
            return std::ceil((widest + 0.5f) / scale);
        }
    }

    project_settings_panel::project_settings_panel() :
        editor_panel("Project settings") {}

    project_settings_panel::~project_settings_panel() = default;

    std::string project_settings_panel::field_pointer(std::string_view section, std::string_view key) {
        if (section.empty()) {
            return std::format("/{}", key);
        }
        return std::format("/{}/{}", section, key);
    }

    bool project_settings_panel::apply_setting(
      editor_context &context,
      std::string_view section,
      std::string_view key,
      const core::json::document &value
    ) {
        const engine::project *project = context.project();
        if (project == nullptr) {
            mLastError = "no project is open";
            mErrorPointer.clear();
            return false;
        }
        const core::json::document file = project->to_json();
        const core::json::value stored = section.empty() ? file.root()[key] : file.root()[section][key];
        if (same_value(stored, value.root())) {
            mLastError.clear();
            mErrorPointer.clear();
            return true;
        }
        // A merge patch of the one member: project.set_settings keeps every other member of the file as it is.
        core::json::document settings = core::json::document::object();
        if (section.empty()) {
            settings.set(key, value);
        } else {
            core::json::document members = core::json::document::object();
            members.set(key, value);
            settings.set(section, members);
        }
        ++mEditsSent;
        const core::result<core::json::document> result = support::run_command(
          context,
          "project.set_settings",
          core::json::object({{"settings", settings}})
        );
        if (!result.has_value()) {
            mErrorPointer = field_pointer(section, key);
            mLastError = std::format("{}: {}", mErrorPointer, support::error_text(result.get_error()));
            return false;
        }
        mLastError.clear();
        mErrorPointer.clear();
        return true;
    }

    void project_settings_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void project_settings_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mFieldsDrawn = 0;
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        if (!shell.begin_content()) {
            return;
        }
        const engine::project *project = context.project();
        if (project == nullptr) {
            end_edit();
            (void) kit::empty_state(NO_PROJECT_KEY, {.text = "No project is open"});
            return;
        }
        const core::json::document file = project->to_json();
        mEditSeen = false;
        {
            // No pins in project settings: the rows keep no pin slot. The labels are sentences ("Max fixed steps per
            // frame"): the slot is as wide as the widest, as long as the values keep 3.16.3's 198 px, which a vector's
            // three fields need; a label the slot cuts then wraps onto lines of its own (the default 340 px dock cut
            // "Max frame delta seconds"), so every label reads whole.
            const kit::kit_context &kit = kit::require_kit();
            const f32 room = kit::property_label_room(std::max(0.0f, kit::available_width()), false, kit.tokens());
            const f32 labelWidth = std::min(widest_label(file.root(), kit), room);
            kit::property_grid grid(GRID_KEY, {.pinColumn = false, .labelWidth = labelWidth});
            draw_project_section(context, grid, file);
            for (const auto [key, item] : file.root().members()) {
                if (item.is_object() || item.is_array()) {
                    draw_section(context, grid, key, item);
                }
            }
        }
        if (!mEditSeen) {
            // The dragged field stopped being drawn (its section was closed, its member went): its edit ends with it.
            end_edit();
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void project_settings_panel::draw_project_section(
      editor_context &context,
      kit::property_grid &grid,
      const core::json::document &file
    ) {
        const engine::project *project = context.project();
        kit::property_section section(grid, PROJECT_SECTION_KEY, {.title = "Project"});
        if (!section.open()) {
            return;
        }
        // Wrapped, so it is read whole however narrow the panel.
        support::section_note(section, APPLY_NOTE, kit::colour_token::FAINT);
        {
            const std::string label = display::field_title(FOLDER_KEY);
            const kit::property_row row(section, field_pointer({}, FOLDER_KEY), {.label = label, .wrapLabel = true});
            draw_read_only(row, support::utf8_from_path(project->root_directory()));
            ++mFieldsDrawn;
        }
        for (const auto [key, item] : file.root().members()) {
            if (item.is_object() || item.is_array()) {
                continue;
            }
            draw_row(context, section, {}, key, item, !is_read_only_member(key));
        }
    }

    void project_settings_panel::draw_section(
      editor_context &context,
      kit::property_grid &grid,
      std::string_view section,
      const core::json::value &members
    ) {
        const std::string title = display::sentence_words(section);
        kit::property_section body(grid, section, {.title = title});
        if (!body.open()) {
            return;
        }
        if (members.size() == 0) {
            // An empty section, a list or an object alike (no layer named, no module's extension), says so as an empty
            // list member does: None in the values column (the v11 images: a section note beside a row's value).
            const kit::property_row row(body, field_pointer(section, EMPTY_ROW_KEY), {});
            draw_read_only(row, EMPTY_TEXT);
            return;
        }
        if (members.is_array()) {
            // A top-level list (the scene's layer names): one read-only row per entry, labelled with its number as the
            // engine numbers them.
            for (usize index = 0; index < members.size(); ++index) {
                const std::string label = std::to_string(index);
                const kit::property_row row(body, field_pointer(section, label), {.label = label, .wrapLabel = true});
                draw_read_only(row, display_text(members[index]));
                ++mFieldsDrawn;
            }
            return;
        }
        const bool editable = section != EXTENSIONS_SECTION;
        for (const auto [key, item] : members.members()) {
            draw_row(context, body, section, key, item, editable);
        }
    }

    void project_settings_panel::draw_row(
      editor_context &context,
      kit::property_section &section,
      std::string_view sectionKey,
      std::string_view key,
      const core::json::value &stored,
      bool editable
    ) {
        const std::string pointer = field_pointer(sectionKey, key);
        {
            // The label in sentence words ("Max fixed steps per frame"), wrapped where the slot would cut it; the row's
            // tooltip names the member in the file ("time.max_fixed_steps_per_frame in project.json").
            const std::string label = display::field_title(key);
            const std::string hint = std::format("{} in project.json", file_key(sectionKey, key));
            kit::property_row row(section, pointer, {.label = label, .hint = hint, .wrapLabel = true});
            if (editable) {
                draw_field(context, row, sectionKey, key, label, stored);
            } else {
                draw_read_only(row, display_text(stored));
            }
            ++mFieldsDrawn;
        }
        if (!mLastError.empty() && mErrorPointer == pointer) {
            // Under the row it is about: the edit was refused and the stored value stayed. Wrapped, so it is read
            // whole.
            support::section_note(section, mLastError, kit::colour_token::ERR);
        }
    }

    void project_settings_panel::draw_field(
      editor_context &context,
      const kit::property_row &row,
      std::string_view section,
      std::string_view key,
      std::string_view label,
      const core::json::value &stored
    ) {
        const std::string pointer = field_pointer(section, key);
        const bool held = mEditPointer == pointer;
        mEditSeen = mEditSeen || held;
        const core::json::value current = held ? mEditValue.root() : stored;
        const kit::rect slot = row.line(0);
        const choice_list choices = choices_of(section, key);
        if (current.is_bool()) {
            // A check box sends at once.
            const bool checked = current.as_bool();
            if (kit::checkbox(VALUE_KEY, {.checked = checked, .name = label}, slot)) {
                (void) apply_setting(context, section, key, core::json::init_value(!checked).to_document());
            }
            return;
        }
        if (current.is_string() && choices.count > 0) {
            // A choice sends at once, when another option is picked; a stored spelling of none shows as it is.
            // Shown by its name ("Framework-dependent"), written as the file's id.
            const std::string_view text = current.as_string();
            const std::span<const std::string_view> names = choices.names();
            const auto found = std::find(names.begin(), names.end(), text);
            usize selected = static_cast<usize>(found - names.begin());
            const kit::enum_field_props props = {.names = choices.shown(), .placeholder = text};
            if (kit::enum_field(VALUE_KEY, selected, props, slot).committed && selected < names.size()) {
                const std::string option(names[selected]);
                (void) apply_setting(context, section, key, core::json::init_value(option).to_document());
            }
            return;
        }
        if (current.is_string()) {
            // A text field writes its value only when its edit is committed.
            std::string text(current.as_string());
            if (kit::text_field(VALUE_KEY, text, {}, slot).committed) {
                (void) apply_setting(context, section, key, core::json::init_value(text).to_document());
            }
            return;
        }
        const std::string_view unit = unit_of(section, key);
        if (current.is_number() && current.is_integer()) {
            i64 number = current.as_i64();
            const kit::number_field_props props = {.speed = INTEGER_SPEED, .unit = unit};
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, slot);
            if (edit.started || edit.changed) {
                hold_edit(pointer, core::json::init_value(number).to_document());
            }
            if (edit.committed) {
                end_edit();
                (void) apply_setting(context, section, key, core::json::init_value(number).to_document());
            } else if (edit.cancelled) {
                end_edit();
            }
            return;
        }
        if (current.is_number()) {
            f64 number = current.as_f64();
            const kit::number_field_props props = {.speed = FLOAT_SPEED, .unit = unit};
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, slot);
            if (edit.started || edit.changed) {
                hold_edit(pointer, core::json::init_value(number).to_document());
            }
            if (edit.committed) {
                end_edit();
                (void) apply_setting(context, section, key, core::json::init_value(number).to_document());
            } else if (edit.cancelled) {
                end_edit();
            }
            return;
        }
        if (is_vector3(current)) {
            std::array<f32, 3> vector = {current[0].as_f32(), current[1].as_f32(), current[2].as_f32()};
            const kit::vector_field_props props = {.number = {.speed = FLOAT_SPEED}};
            const kit::edit_result edit = kit::vector_field(VALUE_KEY, vector, props, slot);
            const core::json::document edited = core::json::array({vector[0], vector[1], vector[2]});
            if (edit.started || edit.changed) {
                hold_edit(pointer, core::json::array({vector[0], vector[1], vector[2]}));
            }
            if (edit.committed) {
                end_edit();
                (void) apply_setting(context, section, key, edited);
            } else if (edit.cancelled) {
                end_edit();
            }
            return;
        }
        draw_read_only(row, display_text(current));
    }

    void project_settings_panel::draw_read_only(const kit::property_row &row, std::string_view text) {
        // Text, not a field: nothing here takes an edit. A value the slot cuts shows whole while the pointer rests on
        // it.
        const kit::rect slot = row.line(0);
        kit::label({.text = text, .colour = kit::colour_token::MUTED}, slot);
        if (kit::require_kit().metrics().measure(kit::type_role::BODY, text).x > slot.width()) {
            (void) kit::tooltip(text);
        }
    }

    void project_settings_panel::hold_edit(std::string_view pointer, core::json::document value) {
        mEditPointer.assign(pointer);
        mEditValue = std::move(value);
        // Drawn this frame: the edit goes on into the next.
        mEditSeen = true;
    }

    void project_settings_panel::end_edit() {
        mEditPointer.clear();
        mEditValue = core::json::document::object();
    }
}
