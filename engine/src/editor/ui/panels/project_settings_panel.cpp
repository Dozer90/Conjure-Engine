#include "conjure/editor/ui/panels/project_settings_panel.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/property_help.h"
#include "editor/core/script_build.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/display_text.h"
#include "editor/ui/include_files.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/panels/project_list_sections.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/settings_window.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/assert.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/light.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/renderer.h"

    #include "conjure/core/reflect/field_info.h"
    #include "conjure/core/reflect/json_conversion.h"
    #include "conjure/core/reflect/type_info.h"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        // The Project page's members: the ones a person edits, then those shown under About This Project after the
        // folder. The editor's file system is mounted on the two roots while the project is open, so they only show.
        constexpr std::array<std::string_view, 3> PROJECT_MEMBERS = {"name", "version", "startup_scene"};
        constexpr std::array<std::string_view, 3> ABOUT_MEMBERS = {"engine_version", "assets_root", "cooked_root"};

        // Opaque per-module sections are the modules' business: shown, never edited here.
        constexpr std::string_view EXTENSIONS_SECTION = "extensions";

        constexpr std::string_view FOLDER_KEY = "folder";
        constexpr std::string_view ICON_KEY = "icon";
        constexpr std::string_view PHYSICS_LAYERS_KEY = "physics_layers";
        constexpr std::string_view RUNTIME_SECTION = "runtime_components";
        constexpr std::string_view TEXT_SECTION = "ui/text";
        constexpr std::string_view TEXT_LIMITS_TITLE = "Advanced";

        // The pages in the order of the list. A page of the Modules group is the settings object of the file with its
        // key; Layers and Sound Groups are drawn by project_list_sections.
        constexpr std::array<settings_page, 12> PAGES = {{
            {project_settings_panel::PROJECT_SECTION_KEY, "Project"},
            {"window", "Window"},
            {"time", "Time"},
            {project_settings_panel::LAYERS_PAGE, "Layers"},
            {"extensions", "Extensions"},
            {"modules", "All Modules", "Modules"},
            {"assets", "Assets", "Modules"},
            {"audio", "Audio", "Modules"},
            {"physics", "Physics", "Modules"},
            {"rendering", "Rendering", "Modules"},
            {"scripting", "Scripting", "Modules"},
            {"ui", "UI", "Modules"},
        }};

        // The fields' widths at 100 % UI scale.
        constexpr f32 TEXT_WIDTH = 260.0f;
        constexpr f32 SHORT_TEXT_WIDTH = 90.0f;
        constexpr f32 NUMBER_WIDTH = 90.0f;
        constexpr f32 CHOICE_WIDTH = 160.0f;

        // The icon's row: the picture large, and beside it the sizes the systems show, each at 100 % UI scale.
        constexpr f32 ICON_LARGE = 128.0f;
        constexpr std::array<f32, 3> ICON_SMALL = {48.0f, 32.0f, 16.0f};
        constexpr f32 ICON_GAP = 12.0f;
        constexpr f32 ICON_COLUMN_GAP = 18.0f;
        constexpr f32 ICON_LINE = 16.0f;
        constexpr f32 ICON_BUTTON = 26.0f;
        constexpr f32 ICON_BUTTON_GAP = 6.0f;
        constexpr f32 ICON_SHAPE_WIDTH = 110.0f;
        constexpr f32 ICON_HEIGHT = ICON_SMALL.front() + ICON_LINE + 2.0f * ICON_BUTTON + 3.0f * ICON_GAP;

        // How the systems cut an icon, as the corner's share of its side.
        constexpr std::array<std::string_view, 3> ICON_SHAPES = {"Sharp", "Rounded", "Circular"};
        constexpr std::array<f32, 3> ICON_ROUNDING = {0.0f, 0.22f, 0.5f};

        constexpr kit::widget_options ICON_PICTURE = {
          .kind = kit::widget_kind::PICTURE, .interactive = false, .hoverable = false, .focusable = false,
        };

        // A page of drawn letters is 512 x 512 pixels of one byte: four of them are a megabyte.
        constexpr f64 TEXT_PAGES_PER_MB = 4.0;

        // What an empty section (no member, no layer name) and an empty list say, one way for every one of them: a
        // value in the values column (an empty section's row has no label).
        constexpr std::string_view EMPTY_TEXT = "None";
        constexpr std::string_view EMPTY_ROW_KEY = "#none";

        // The help of other lists the panel only shows.
        constexpr std::string_view LIST_EDIT_HINT = "To change it, close the project and edit the project file.";

        // A read-only flag, as the Profiler's read: an editable one is a checkbox.
        constexpr std::string_view YES_TEXT = "Yes";
        constexpr std::string_view NO_TEXT = "No";

        // A number field's drag: whole steps for an integer, hundredths for a float.
        constexpr f64 INTEGER_SPEED = 1.0;
        constexpr f64 PROJECT_SETTINGS_PANEL_FLOAT_SPEED = 0.01;

        /// <summary>
        /// The spellings a string setting accepts, when it names one of the engine's choices, and the name each shows
        /// as (the file's id, "framework-dependent", is no name a person reads).
        /// </summary>
        struct choice_list {
            std::array<std::string_view, 9> options = {};
            std::array<std::string_view, 9> labels = {};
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
            if (section == "audio" && key == "backend") {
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
            } else if (section == "window" && key == "aspect_ratio") {
                // The common ones; the file takes any other, which the row shows as it is.
                choices.options = {"fill", "16:9", "16:10", "4:3", "3:2", "21:9", "1:1", "9:16", "3:4"};
                choices.labels = choices.options;
                choices.labels[0] = "Fill the window";
                choices.count = choices.options.size();
            } else if (section == "ui" && key == "scale_policy") {
                choices.options = {
                    engine::to_string(conjure::ui::scale_policy::MATCH_MIN),
                    engine::to_string(conjure::ui::scale_policy::MATCH_HEIGHT),
                    engine::to_string(conjure::ui::scale_policy::PHYSICAL),
                };
                choices.labels = {"Fit Width and Height", "Match Height", "Screen's Scale"};
                choices.count = 3;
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

        /// <summary>
        /// What a setting that names an asset takes: the asset's type, and what its slot says to a drop of another.
        /// Without a type for every other setting.
        /// </summary>
        struct asset_setting {
            std::string_view type = {};
            std::string_view refusal = {};
        };

        [[nodiscard]] asset_setting asset_setting_of(std::string_view section, std::string_view key) noexcept {
            if (section.empty() && key == "startup_scene") {
                return {.type = "conjure.scene.scene", .refusal = "Choose a scene."};
            }
            if (section == "ui" && key == "registry") {
                return {.type = "conjure.ui.registry", .refusal = "Choose a UI registry."};
            }
            if (section == "ui" && key == "default_font") {
                return {.type = "conjure.text.font", .refusal = "Choose a font document."};
            }
            return {};
        }

        // Two or three numbers: a size or the gravity.
        [[nodiscard]] bool is_vector(const core::json::value &item) noexcept {
            return item.is_array() && (item.size() == 2 || item.size() == 3) && item[0].is_number() &&
              item[1].is_number() && (item.size() == 2 || item[2].is_number());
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

        /// <summary>
        /// 'help', and on a line after it how to change a list the panel only shows.
        /// </summary>
        [[nodiscard]] std::string with_edit_hint(std::string_view help) {
            return help.empty() ? std::string(LIST_EDIT_HINT) : std::format("{}\n{}", help, LIST_EDIT_HINT);
        }

        /// <summary>
        /// Members of the file that no page shows. The first two mark the file itself. A module is switched off in the
        /// file alone, but the switch of one that is off shows: its page would otherwise look as if the module ran, and
        /// nothing could turn it on. The backend and its validation are each computer's own choice in Preferences, the
        /// file's backend being the one an export starts from.
        /// </summary>
        [[nodiscard]] bool is_hidden(
          std::string_view section,
          std::string_view key,
          const core::json::value &item
        ) noexcept {
            if (section.empty()) {
                return key == "schema_version" || key == "cooked";
            }
            if (key == "enabled") {
                return !item.is_bool() || item.as_bool();
            }
            return section == "rendering" && (key == "backend" || key == "gpu_validation");
        }

        /// <summary>
        /// Whether a page draws a member of its settings object where it stands in the file. Not one that is_hidden, a
        /// list with a section of its own (project_list_sections), or, with 'renderDefaults', the rendering defaults,
        /// which are drawn a group each. The search looks at the same members, so it lists no page for one of these.
        /// </summary>
        [[nodiscard]] bool has_own_row(
          std::string_view section,
          std::string_view key,
          const core::json::value &item,
          bool renderDefaults
        ) noexcept {
            const bool listed = (section == "audio" && key == "groups") ||
              (section == EXTENSIONS_SECTION && key == PHYSICS_LAYERS_KEY);
            const bool grouped = renderDefaults && key == project_settings_panel::DEFAULTS_KEY;
            return !is_hidden(section, key, item) && !listed && !grouped;
        }

        /// <summary>
        /// A member's label: its name in sentence words, except where people know it by another one.
        /// </summary>
        [[nodiscard]] std::string label_of(std::string_view section, std::string_view key) {
            if (section == "assets" && key == "always_include") {
                return "Always Export";
            }
            if (section.empty() && key == "engine_version") {
                return "Made with";
            }
            if (section == TEXT_SECTION && key == "dynamic_pool_pages") {
                return "Text memory";
            }
            if (section == TEXT_SECTION && key == "rasterise_per_frame") {
                return "New characters per frame";
            }
            return display::field_title(key);
        }

        /// <summary>
        /// A refused edit in plain words for the note under its row: last_error() without the place and
        /// file, which that row already says. "/window/height: game.cnjr height: expected a whole
        /// number from 0 to 9, got -5" is "Enter a whole number from 0 to 9, not -5.".
        /// </summary>
        [[nodiscard]] std::string refusal_note(std::string_view text, std::string_view pointer) {
            const auto drop_first = [&text](const auto &isPlace) {
                constexpr std::string_view SEPARATOR = ": ";
                const usize end = text.find(SEPARATOR);
                if (end != std::string_view::npos && isPlace(text.substr(0, end))) {
                    text.remove_prefix(end + SEPARATOR.size());
                }
            };
            drop_first([pointer](std::string_view part) {
                return part == pointer;
            });
            drop_first([pointer](std::string_view part) {
                // The last word is the setting: "game.cnjr height", "args.settings.icon", "rendering/defaults/ssao".
                const std::string_view word = part.substr(part.find_last_of(' ') + 1);
                return word.find('/') != std::string_view::npos ||
                  word.substr(word.find_last_of('.') + 1) == pointer.substr(pointer.find_last_of('/') + 1);
            });
            std::string note(text);
            if (note.starts_with("expected ") || note.starts_with("Expected ")) {
                note.replace(0, std::string_view("expected").size(), "Enter");
                note = core::str::replace_all(note, ", got ", ", not ");
            }
            note = core::str::replace_all(note, ": expected ", ". Enter ");
            // A setting named in the reason has its row's name.
            std::string words = {};
            for (const std::string_view word : core::str::split(note, ' ')) {
                const bool key = word.find('_') != std::string_view::npos &&
                  word.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
                words += words.empty() ? "" : " ";
                words += key ? display::field_title(word) : std::string(word);
            }
            if (!words.empty()) {
                words.front() = core::str::to_upper(words.front());
                if (words.find_last_of(".!?") != words.size() - 1) {
                    words += '.';
                }
            }
            return words;
        }

        /// <summary>
        /// Where a member is in project.json, as its row's menu copies it: "window.width", or "startup_scene" for a
        /// top-level member.
        /// </summary>
        [[nodiscard]] std::string file_key(std::string_view section, std::string_view key) {
            if (section.empty()) {
                return std::string(key);
            }
            std::string name(section);
            std::replace(name.begin(), name.end(), '/', '.');
            if (name.find('~') != std::string::npos) {
                name = core::str::replace_all(core::str::replace_all(name, "~1", "/"), "~0", "~");
            }
            return std::format("{}.{}", name, key);
        }

        [[nodiscard]] const engine::ui_text_field *text_field_of(std::string_view section, std::string_view key) {
            if (section == TEXT_SECTION) {
                for (const auto &field : engine::ui_text_fields()) {
                    if (field.key == key) {
                        return &field;
                    }
                }
            }
            return nullptr;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        constexpr std::string_view RENDERING_SECTION = "rendering";

        /// <summary>
        /// The key of a row, group or header of the rendering section's Defaults: "/rendering/defaults" alone,
        /// "/rendering/defaults/ssao" for a group, "/rendering/defaults/ssao/radius" for a field's row (its key in the
        /// file): the slash path of a read_render_settings problem after a '/'.
        /// </summary>
        [[nodiscard]] std::string defaults_pointer(std::string_view group = {}, std::string_view key = {}) {
            std::string pointer =
              project_settings_panel::field_pointer(RENDERING_SECTION, project_settings_panel::DEFAULTS_KEY);
            if (!group.empty()) {
                pointer += '/';
                pointer += group;
            }
            if (!key.empty()) {
                pointer += '/';
                pointer += key;
            }
            return pointer;
        }

        // The Defaults groups' titles in render_settings_group order: the words people read, where the file's keys
        // are the engine's ("ssao" is the ambient occlusion).
        constexpr std::array<std::string_view, renderer::SETTINGS_GROUP_COUNT> GROUP_TITLES = {
            "Post Process", "Shadows", "Ambient Occlusion", "Anti-Aliasing",
        };

        // The MSAA sample count is a choice of the four counts the renderer knows, never a number to drag: a drag
        // would offer 3, 5, 6 and 7 only for project.set_settings to refuse them. The counts this machine cannot
        // render are greyed and cannot be picked from the panel (owner Q1 B); a count the file already holds still
        // shows as the value, and the renderer lowers it at runtime to the largest it has below. A project that
        // targets stronger GPUs sets their count in project.json, which project.set_settings accepts too.
        constexpr std::array<std::string_view, 4> MSAA_NAMES = {"Off", "2x", "4x", "8x"};
        constexpr std::array<u32, 4> MSAA_COUNTS = {1, 2, 4, 8};
        static_assert(MSAA_COUNTS.back() == renderer::MAX_MSAA_SAMPLE_COUNT, "the MSAA choice names every count");

        // Every MSAA count of the choice as a mask whose bit value is the count (1 | 2 | 4 | 8).
        constexpr u32 ALL_MSAA_COUNTS = [] {
            u32 mask = 0;
            for (const u32 count : MSAA_COUNTS) {
                mask |= count;
            }
            return mask;
        }();

        /// <summary>
        /// The MSAA sample counts this machine can render, as renderer::supported_msaa_sample_counts gives them (bit
        /// value = count, bit 1 always set); without a renderer Off alone, as the binding answers (anti-aliasing
        /// design 14). The renderer asks for its render thread: the main thread that created it, which draws the
        /// panels.
        /// </summary>
        [[nodiscard]] u32 msaa_counts_here(editor_context &context) {
            const renderer::renderer *drawing = context.renderer();
            return drawing != nullptr ? drawing->supported_msaa_sample_counts() : 1u;
        }

        constexpr std::string_view MSAA_FIELD = "msaaSampleCount";
        constexpr std::string_view FXAA_SUBPIXEL_FIELD = "fxaaSubpixel";
        constexpr std::string_view DEFAULT_FILTER_FIELD = "defaultFilter";

        /// <summary>
        /// True for the Anti-aliasing group's MSAA sample count, the one row drawn as the MSAA choice.
        /// </summary>
        [[nodiscard]] bool is_msaa_row(renderer::render_settings_group group, std::string_view field) noexcept {
            return group == renderer::render_settings_group::ANTI_ALIASING && field == MSAA_FIELD;
        }

        /// <summary>
        /// A settings group's reflection description and its values inside a render_settings.
        /// </summary>
        struct group_view {
            const core::reflect::type_info *type = nullptr;
            const void *data = nullptr;
        };

        /// <summary>
        /// The group of 'settings' that 'group' names, with its type's description; empty for COUNT.
        /// </summary>
        [[nodiscard]] group_view group_of(
          const renderer::render_settings &settings,
          renderer::render_settings_group group
        ) noexcept {
            switch (group) {
                case renderer::render_settings_group::POST_PROCESS: {
                    return {core::reflect::type_info_of<renderer::post_process_settings>(), &settings.postProcess};
                }
                case renderer::render_settings_group::SHADOWS: {
                    return {core::reflect::type_info_of<renderer::shadow_settings>(), &settings.shadows};
                }
                case renderer::render_settings_group::SSAO: {
                    return {core::reflect::type_info_of<renderer::ssao_settings>(), &settings.ssao};
                }
                case renderer::render_settings_group::ANTI_ALIASING: {
                    return {core::reflect::type_info_of<renderer::anti_aliasing_settings>(), &settings.antiAliasing};
                }
                case renderer::render_settings_group::COUNT: {
                    return {};
                }
            }
            return {};
        }

        /// <summary>
        /// The group whose project key is 'key' ("ssao"); nullopt for a key no group has.
        /// </summary>
        [[nodiscard]] std::optional<renderer::render_settings_group> group_named(std::string_view key) noexcept {
            for (usize index = 0; index < renderer::SETTINGS_GROUP_COUNT; ++index) {
                const renderer::render_settings_group group = static_cast<renderer::render_settings_group>(index);
                if (renderer::to_string(group) == key) {
                    return group;
                }
            }
            return std::nullopt;
        }

        /// <summary>
        /// A group of 'settings' as reflection JSON (camelCase members, enumerators in upper case), what the
        /// Inspector's drawers read; an empty object for a group without a description. A description that cannot
        /// write the group is a programmer error: it asserts and gives the empty object, so the group's rows show no
        /// value (null as text, the MSAA choice Off).
        /// </summary>
        [[nodiscard]] core::json::document reflected_group(
          const renderer::render_settings &settings,
          renderer::render_settings_group group
        ) {
            const group_view view = group_of(settings, group);
            if (view.type == nullptr) {
                return core::json::document::object();
            }
            core::result<core::json::document> values = core::reflect::to_json_document(*view.type, view.data);
            if (!values.has_value()) {
                CONJURE_ASSERT(
                  false,
                  "the reflection of the {} settings cannot write them: {}: {}",
                  renderer::to_string(group),
                  values.get_error().code_name(),
                  values.get_error().message()
                );
                return core::json::document::object();
            }
            return std::move(values).value();
        }

        /// <summary>
        /// The key of a field in project.json ("manual_ev100" of "manualEv100"): the one member of the group object
        /// render_setting_leaf_to_json writes, so the panel spells keys as the renderer reads them.
        /// </summary>
        [[nodiscard]] std::string file_key_of(renderer::render_settings_group group, std::string_view field) {
            const core::json::document leaf = renderer::render_setting_leaf_to_json(group, field, core::json::value{});
            for (const auto [key, item] : leaf.root()[renderer::to_string(group)].members()) {
                (void) item;
                return std::string(key);
            }
            return {};
        }

        /// <summary>
        /// A Defaults row's label: its field's name in sentence words, and MSAA by its letters, as people know it.
        /// </summary>
        [[nodiscard]] std::string default_label_of(renderer::render_settings_group group, std::string_view field) {
            return is_msaa_row(group, field) ? "MSAA" : display::field_title(field);
        }

        /// <summary>
        /// A Defaults group in project.json: "rendering.defaults.ssao".
        /// </summary>
        [[nodiscard]] std::string defaults_group_name(renderer::render_settings_group group) {
            return file_key(
              file_key(RENDERING_SECTION, project_settings_panel::DEFAULTS_KEY), renderer::to_string(group)
            );
        }

        /// <summary>
        /// How the search finds a Defaults group, by its title or its name in the file: all its rows show then.
        /// </summary>
        [[nodiscard]] settings_match match_default_group(
          const settings_window &window,
          renderer::render_settings_group group
        ) {
            return window.match_section({GROUP_TITLES[static_cast<usize>(group)], defaults_group_name(group)});
        }

        /// <summary>
        /// How the search finds a Defaults row, by its label, its field's name in words ("MSAA sample count"), its name
        /// in the file ("rendering.defaults.ssao.radius"), or its help.
        /// </summary>
        [[nodiscard]] settings_match match_default_field(
          const settings_window &window,
          renderer::render_settings_group group,
          const core::reflect::type_info &type,
          const core::reflect::field_info &field
        ) {
            return window.match_row(
              {
                default_label_of(group, field.name),
                display::field_title(field.name),
                file_key(defaults_group_name(group), file_key_of(group, field.name)),
              },
              help::field_text(type, field)
            );
        }

        /// <summary>
        /// Whether a Defaults field has a row now. The FXAA subpixel does nothing without FXAA: it shows only for it,
        /// or while the file's group, 'stored', holds the key, so a stray key can still be reset or its problem fixed.
        /// </summary>
        [[nodiscard]] bool has_default_row(
          const renderer::render_settings &live,
          const core::json::value &stored,
          renderer::render_settings_group group,
          const core::reflect::field_info &field
        ) {
            const bool subpixel =
              group == renderer::render_settings_group::ANTI_ALIASING && field.name == FXAA_SUBPIXEL_FIELD;
            return !subpixel || live.antiAliasing.post == renderer::post_anti_aliasing::FXAA ||
              stored.contains(file_key_of(group, field.name));
        }

        /// <summary>
        /// False for the one enumerator the settings refuse although the enum has it: a shadow filter of DEFAULT
        /// ("the shadow settings' filter", a light's choice) as the shadows' own filter (read_render_settings refuses
        /// it), so the choice never offers it.
        /// </summary>
        [[nodiscard]] bool is_offered(
          renderer::render_settings_group group,
          const core::reflect::field_info &field,
          i64 enumerator
        ) noexcept {
            return group != renderer::render_settings_group::SHADOWS || field.name != DEFAULT_FILTER_FIELD ||
              enumerator != static_cast<i64>(renderer::shadow_filter::DEFAULT);
        }

        /// <summary>
        /// An f32 as the f64 its shortest text reads (0.06f as 0.06, not 0.0599999986...), so project.json holds the
        /// number the field showed; it reads back to the same f32.
        /// </summary>
        [[nodiscard]] f64 decimal_f64(f32 number) {
            std::array<char, 32> digits = {};
            const std::to_chars_result written = std::to_chars(digits.data(), digits.data() + digits.size(), number);
            if (written.ec != std::errc()) {
                return static_cast<f64>(number);
            }
            const std::string_view text(digits.data(), static_cast<usize>(written.ptr - digits.data()));
            return core::str::parse_double(text).value_or(static_cast<f64>(number));
        }

        /// <summary>
        /// A field's value in project.json form as a row's tooltip shows it, which is as the row's own field does: an
        /// MSAA count by its name ("Off"), an enumerator in sentence words ("ACES fitted"), a flag as On or Off, an f32
        /// as the number field writes it ("0.04", "1"), anything else as core::json writes it ("4").
        /// </summary>
        [[nodiscard]] std::string shown_value_text(
          renderer::render_settings_group group,
          const core::reflect::field_info &field,
          const core::json::value &item
        ) {
            if (is_msaa_row(group, field.name)) {
                const auto found = std::find(MSAA_COUNTS.begin(), MSAA_COUNTS.end(), item.as_u64(1));
                if (found != MSAA_COUNTS.end()) {
                    return std::string(MSAA_NAMES[static_cast<usize>(found - MSAA_COUNTS.begin())]);
                }
            }
            if (item.is_string()) {
                return display::sentence_words(item.as_string());
            }
            if (item.is_bool()) {
                return item.as_bool() ? "On" : "Off";
            }
            if (field.kind == core::reflect::field_kind::F32 && item.is_number()) {
                std::array<char, 32> buffer = {};
                return std::string(kit::format_number(static_cast<f64>(item.as_f32()), -1, true, buffer));
            }
            return core::json::document::from_value(item).to_string(false);
        }

        /// <summary>
        /// True when an edited Defaults value equals the live one: an f32 field's as an f32 (a field that showed 0.06
        /// sends 0.06, which the live 0.0599999986 is), an enumerator without regard to ASCII case (as the renderer
        /// reads it), the rest as same_value compares them.
        /// </summary>
        [[nodiscard]] bool same_default(
          const core::reflect::field_info &field,
          const core::json::value &live,
          const core::json::value &edited
        ) {
            if (!live.is_valid()) {
                return false;
            }
            if (field.kind == core::reflect::field_kind::F32 && live.is_number() && edited.is_number()) {
                return live.as_f32() == static_cast<f32>(edited.as_f64());
            }
            if (live.is_string() && edited.is_string()) {
                return core::str::iequals(live.as_string(), edited.as_string());
            }
            return same_value(live, edited);
        }
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// One Defaults row: its field, where it is in the file and what it shows.
    /// </summary>
    struct project_settings_panel::default_row {
        renderer::render_settings_group group = renderer::render_settings_group::POST_PROCESS;
        const core::reflect::field_info *field = nullptr;
        std::string_view groupKey = {};                 // the group's project key, "ssao"
        std::string fileKey = {};                       // the field's key in the file, "radius"
        std::string pointer = {};                       // the row's key, "/rendering/defaults/ssao/radius"
        std::string label = {};                         // "Radius"
        std::string engineDefault = {};                 // the engine's default as the row shows it, "Off"
        std::string_view help = {};                     // what the setting does
        core::json::value live = {};                    // the live value as reflection JSON
        bool inFile = false;                            // the file holds the key
    };
#endif

    struct project_settings_panel::ui_settings {
        static constexpr std::string_view RECOMPILE = "Recompile scripts after UI regeneration";
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        static constexpr bool RECOMPILES = true;
#else
        static constexpr bool RECOMPILES = false;
#endif
        static constexpr f32 BUTTON_WIDTH = 105.0f;     // at 100 %, as LEAST_FIELD_WIDTH
        static constexpr f32 LEAST_FIELD_WIDTH = 120.0f;

        enum class phase : u8 { CURRENT, STALE, REQUESTED, WORKING, FINISHED, FAILED };

        // What a build of the project's scripts would do, or did. NONE where there is nothing to compile.
        enum class build : u8 { NONE, CURRENT, OUTDATED, COMPILING, FAILED };

        phase state = phase::CURRENT;
        std::filesystem::path project = {};
        std::string path = {};
        u64 revision = 0;
        u64 assets = 0;
        bool seen = false;
        bool refresh = true;
        editor::support::ui_registry_view registry = {};
        std::string problem = {};
        std::string choiceProblem = {};
        f32 left = 0.0f;
        bool compileWanted = false;     // the names were written, and the workspace has not started the build yet
        bool warned = false;            // that the checkbox could not be saved

        // The registry's row holds its field, the checkbox under it, and Generate UI beside both. Where the button
        // would leave no room for the registry's name, it stands on a line between the two.
        [[nodiscard]] static bool button_below(f32 width) {
            const auto &tokens = kit::require_kit().tokens();
            return width < (LEAST_FIELD_WIDTH + BUTTON_WIDTH) * tokens.scale + tokens.px(kit::metric::GAP_ROW);
        }

        [[nodiscard]] static u32 lines_of(f32 width) {
            return 1u + (button_below(width) ? 1u : 0u) + (RECOMPILES ? 1u : 0u);
        }

        // Draws what belongs to the registry's field, which ends at 'fieldRight'.
        void beside(editor_context &context, const kit::property_row &row, f32 fieldRight) {
            const auto &tokens = kit::require_kit().tokens();
            const kit::rect &first = row.values();
            const bool below = button_below(first.width());
            const kit::rect line = below ? row.line(1) : first;
            const math::vec2 at(below ? left : fieldRight + tokens.px(kit::metric::GAP_ROW), line.min.y);
            generate(kit::rect::at(at, math::vec2(BUTTON_WIDTH * tokens.scale, line.height())));
            if constexpr (RECOMPILES) {
                // The label's column is free here.
                const kit::rect last = row.line(below ? 2 : 1);
                recompile(context, {math::vec2(row.bounds().min.x, last.min.y), last.max});
            }
        }

        [[nodiscard]] static build build_of(editor_context &context) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (const script_build *scripts = context.scripts(); scripts != nullptr && !context.safe_mode()) {
                switch (scripts->state()) {
                    case script_build_state::CURRENT: return build::CURRENT;
                    case script_build_state::OUTDATED: return build::OUTDATED;
                    case script_build_state::COMPILING: return build::COMPILING;
                    case script_build_state::FAILED: return build::FAILED;
                    case script_build_state::UNAVAILABLE:
                    case script_build_state::NO_SCRIPTS: break;
                }
            }
#else
            (void) context;
#endif
            return build::NONE;
        }

        // A build that runs already may have started before the names were written.
        [[nodiscard]] static constexpr bool to_compile(build scripts) noexcept {
            return scripts == build::OUTDATED || scripts == build::COMPILING || scripts == build::FAILED;
        }

        void read(editor_context &context) {
            seen = true;
            if (busy()) {
                return;
            }
            const auto *database = context.asset_database();
            const u64 latest = database != nullptr ? database->revision() : 0;
            const auto *opened = context.project();
            const auto &configured = opened->description().ui.registry;
            if (!refresh && revision == context.revision() && assets == latest && path == configured) {
                return;
            }
            // Compiling changes the assets too. What the page said about the last generation stays true through it.
            const bool finished = state == phase::FINISHED && !refresh && path == configured;
            refresh = false;
            revision = context.revision();
            assets = latest;
            path = configured;
            project = opened->file_path();
            choiceProblem.clear();
            const auto view = editor::support::read_ui_registry(context);
            registry = view.has_value() ? *view : editor::support::ui_registry_view{};
            const bool stale = !path.empty() && !editor::support::ui_names_current(context);
            state = stale ? phase::STALE : (finished ? phase::FINISHED : phase::CURRENT);
        }

        void advance(editor_context &context) {
            refresh = refresh || !seen;
            seen = false;
            if (state != phase::REQUESTED && state != phase::WORKING) {
                return;
            }
            const auto *opened = context.project();
            if (opened == nullptr || opened->file_path() != project || opened->description().ui.registry != path) {
                state = phase::CURRENT;
                refresh = true;
                return;
            }
            if (state == phase::REQUESTED) {
                // The command is synchronous. Present its disabled button before starting the disk work.
                state = phase::WORKING;
                return;
            }
            const auto result = support::run_status(context, "ui.generate", core::json::document::object());
            state = phase::CURRENT;
            refresh = true;
            read(context);
            if (result.has_value()) {
                state = phase::FINISHED;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                // Check the scripts now, or the page would call them compiled until the editor notices the new names.
                if (script_build *scripts = context.scripts(); scripts != nullptr) {
                    (void) scripts->require_current();
                    compileWanted = context.user_settings().recompileScriptsAfterUi && to_compile(build_of(context));
                }
#endif
            } else {
                state = phase::FAILED;
                if (!registry.missing.empty()) {
                    problem = std::format("{} is missing. Restore its UI file and try again.", registry.missing);
                } else {
                    problem = std::format("Could not generate UI names. {}", result.get_error().message());
                }
            }
        }

        [[nodiscard]] bool busy() const {
            return state == phase::REQUESTED || state == phase::WORKING;
        }

        void generate(const kit::rect &area) {
            const bool primary = state == phase::STALE || state == phase::FAILED;
            const kit::disabled_scope disabled(path.empty() || busy());
            const kit::button_props props = {
              .label = busy() ? "Generating..." : "Generate UI",
              .look = primary ? kit::button_look::PRIMARY : kit::button_look::FRAMED,
              .fill = true,
            };
            if (kit::button("generate_ui", props, area)) {
                state = phase::REQUESTED;
            }
        }

        // Starts under the registry's field, or as far left of it as the label needs to end within 'line'.
        void recompile(editor_context &context, const kit::rect &line) {
            const auto &kit = kit::require_kit();
            bool &chosen = context.user_settings().recompileScriptsAfterUi;
            const kit::checkbox_props props = {.label = RECOMPILE, .checked = chosen};
            const f32 width = std::ceil(kit::measure(props, kit.metrics(), kit.tokens()).x);
            const math::vec2 at(std::max(line.min.x, std::min(left, line.max.x - width)), line.min.y);
            const kit::rect area = kit::rect::at(at, math::vec2(std::min(width, line.width()), line.height()));
            const bool pressed = kit::checkbox("recompile_scripts", props, area);
            (void) kit::tooltip(
              "Compiles your scripts as soon as Generate UI has written the new names. With Hot Reload on, changed "
              "scripts always compile by themselves."
            );
            if (!pressed) {
                return;
            }
            chosen = !chosen;
            if (!context.keeps_column_widths()) {
                return;
            }
            const auto &folder = context.user_config_directory();
            const auto saved = update_user_settings(folder, [chosen](editor_user_settings &settings) {
                settings.recompileScriptsAfterUi = chosen;
            });
            if (!saved.has_value() && !folder.empty() && !std::exchange(warned, true)) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    std::format("Couldn't save {}.", RECOMPILE), saved.get_error().message(), support::SESSION_CHOICE
                  )
                );
            }
        }

        void finished_note(kit::property_section &section, build scripts) const {
            using colour = kit::colour_token;
            if (compileWanted || scripts == build::COMPILING) {
                support::section_note(
                  section, "UI names updated. Compiling your scripts.", colour::MUTED, "view.info", left
                );
            } else if (scripts == build::FAILED) {
                support::section_note(
                  section, "UI names updated, but your scripts have errors.", colour::ERR, "asset.problem", left
                );
            } else if (scripts == build::CURRENT) {
                support::section_note(
                  section, "UI names updated, and your scripts are compiled.", colour::ONLINE, "check.tick", left
                );
            } else {
                support::section_note(
                  section, "UI names updated. Compile your scripts to use them.", colour::ONLINE, "check.tick", left
                );
            }
        }

        void below(editor_context &context, kit::property_section &section) {
            using colour = kit::colour_token;
            if (state == phase::STALE) {
                support::section_note(
                  section, "Your UI names are out of date. Generate them for your scripts.",
                  colour::WARNING, "asset.problem", left
                );
            } else if (busy()) {
                support::section_note(
                  section, "Writing C# names for the screens in this registry.", colour::MUTED, "view.info", left
                );
            } else if (state == phase::FINISHED) {
                finished_note(section, build_of(context));
            } else if (state == phase::FAILED) {
                support::section_note(section, problem, colour::ERR, "asset.problem", left);
            }
            {
                const kit::property_row row(section, "/ui/startScreen", {
                  .label = "Start screen",
                  .hint = "The screen to show before scripts run at the next game start.",
                });
                std::vector<std::string_view> names = {"None"};
                usize selected = registry.startScreen.empty() ? 0 : registry.screens.size() + 1;
                for (const auto &name : registry.screens) {
                    if (name == registry.startScreen) {
                        selected = names.size();
                    }
                    names.emplace_back(name == "None" ? std::string_view("None (screen)") : std::string_view(name));
                }
                const kit::disabled_scope disabled(registry.revision.empty() || busy());
                const kit::enum_field_props props = {.names = names, .placeholder = "None"};
                const auto edit = kit::enum_field(VALUE_KEY, selected, props, setting_slot(row, TEXT_WIDTH));
                if (edit.committed && selected < names.size()) {
                    const std::string_view chosen =
                      selected == 0 ? "" : std::string_view(registry.screens[selected - 1]);
                    const auto result = support::run_status(context, "ui.registry.edit", core::json::object({
                      {"op", "set_start_screen"}, {"name", chosen}, {"expectedRevision", registry.revision}
                    }));
                    if (!result.has_value()) {
                        choiceProblem = result.get_error().message();
                    }
                }
            }
            if (!choiceProblem.empty()) {
                support::section_note(section, choiceProblem, colour::ERR);
            }
        }
    };

    project_settings_panel::project_settings_panel() :
        editor_panel("Project Settings"),
        mWindow(std::make_unique<settings_window>()),
        mLists(std::make_unique<project_list_sections>()),
        mIcon(std::make_unique<project_icon>()),
        mUi(std::make_unique<ui_settings>()),
        mFiles(std::make_unique<include_files>()) {}

    void project_settings_panel::update(editor_context &context) {
        mUi->advance(context);
    }

    project_settings_panel::~project_settings_panel() = default;

    void project_settings_panel::show_page(std::string_view key) {
        mWindow->select(key);
        mWindow->set_query({});
    }

    bool project_settings_panel::take_compile_request(editor_context &context) {
        if (!mUi->compileWanted || context.script_compile_pending()) {
            return false;
        }
        mUi->compileWanted = false;
        return ui_settings::to_compile(ui_settings::build_of(context));
    }

    bool project_settings_panel::lists_focused() const noexcept {
        return is_open() && mFocused && mLists->pending();
    }

    bool project_settings_panel::undo_list_edit() {
        return mLists->undo();
    }

    std::string project_settings_panel::list_question(editor_context &context) const {
        return mLists->question(context);
    }

    bool project_settings_panel::apply_lists(editor_context &context) {
        return mLists->apply(context);
    }

    void project_settings_panel::discard_lists() {
        mLists->discard();
    }

    std::string project_settings_panel::field_pointer(std::string_view section, std::string_view key) {
        // The section is a path. The member is a single token even in a preserved settings object.
        std::string escaped = {};
        if (key.find_first_of("~/") != std::string_view::npos) {
            escaped = core::str::replace_all(core::str::replace_all(key, "~", "~0"), "/", "~1");
            key = escaped;
        }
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
        const std::string pointer = field_pointer(section, key);
        const core::json::value stored = file.at_pointer(pointer);
        const bool title = section == "window" && key == "title" && value.root().is_string();
        const bool clearTitle = title && value.root().as_string().empty();
        const bool inherited = title && !stored.is_valid();
        if ((inherited && (clearTitle || value.root().as_string() == project->game_name())) ||
            (!clearTitle && same_value(stored, value.root()))) {
            mLastError.clear();
            mErrorPointer.clear();
            return true;
        }
        // In a merge patch, null removes the override. The command checks for outside edits before saving.
        core::json::document settings = core::json::document::object();
        if (!(clearTitle ? settings.set_pointer(pointer, nullptr) : settings.set_pointer(pointer, value))) {
            mErrorPointer = pointer;
            mLastError = std::format("{} is not a setting path", pointer);
            return false;
        }
        ++mEditsSent;
        const core::result<core::json::document> result = support::run_command(
          context,
          "project.set_settings",
          core::json::object({{"settings", settings}})
        );
        if (!result.has_value()) {
            mErrorPointer = pointer;
            mLastError = std::format("{}: {}", pointer, support::failure_text({}, result.get_error().message()));
            return false;
        }
        mLastError.clear();
        mErrorPointer.clear();
        return true;
    }

    bool project_settings_panel::apply_render_default(
      editor_context &context,
      std::string_view group,
      std::string_view field,
      const core::json::document &value
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mErrorPointer.clear();
        const engine::project *project = context.project();
        if (project == nullptr) {
            mLastError = "no project is open";
            return false;
        }
        const renderer::render_defaults *defaults = context.engine_context().renderDefaults;
        if (defaults == nullptr) {
            mLastError = "the live rendering defaults are not published";
            return false;
        }
        const std::optional<renderer::render_settings_group> settingsGroup = group_named(group);
        const group_view view = settingsGroup.has_value() ? group_of(defaults->get(), *settingsGroup) : group_view{};
        const core::reflect::field_info *info = view.type == nullptr ? nullptr : view.type->find_field(field);
        if (info == nullptr) {
            mLastError = std::format("rendering.defaults has no field {}.{}", group, field);
            return false;
        }
        const std::string fileKey = file_key_of(*settingsGroup, info->name);
        const std::string pointer = defaults_pointer(group, fileKey);

        // Nothing to send when the edit leaves the file and the picture as they are: the live value already, or the
        // engine default for a key the file does not have. A leaf the editor loaded leniently is sent all the same, so
        // the edit replaces the problem in the file (a problem of its group or of the whole defaults counts too).
        const core::json::document file = project->to_json();
        const core::json::value stored = file.root()[RENDERING_SECTION][DEFAULTS_KEY];
        // An invalid root (a moved-from document) is null too, as render_setting_leaf_to_json writes it.
        const bool engineDefault = value.root().is_null();
        if (engineDefault && !stored[group].contains(fileKey)) {
            mLastError.clear();
            return true;
        }
        const renderer::render_settings_reading reading = renderer::read_render_settings(stored);
        const std::array<std::string, 3> covering = {
            pointer.substr(1), defaults_pointer(group).substr(1), defaults_pointer().substr(1),
        };
        const bool problem = std::any_of(reading.errors.begin(), reading.errors.end(), [&covering](
          const renderer::render_settings_problem &error
        ) {
            return std::find(covering.begin(), covering.end(), error.path) != covering.end();
        });
        const core::json::document live = reflected_group(defaults->get(), *settingsGroup);
        if (!engineDefault && !problem && same_default(*info, live.root()[info->name], value.root())) {
            mLastError.clear();
            return true;
        }

        // A merge patch of the one leaf: project.set_settings keeps every other member of the file and refuses the
        // leaf only when it adds a problem or leaves this one in place, so each of a file's problems is fixed on its
        // own while the others stay; it pushes the merged defaults, read as the editor reads them at startup, to the
        // live defaults, so the picture follows the edit and its undo.
        const core::json::document leaf =
          renderer::render_setting_leaf_to_json(*settingsGroup, info->name, value.root());
        const core::json::document settings =
          core::json::object({{RENDERING_SECTION, core::json::object({{DEFAULTS_KEY, leaf}})}});
        ++mEditsSent;
        const core::result<core::json::document> result = support::run_command(
          context,
          "project.set_settings",
          core::json::object({{"settings", settings}})
        );
        if (!result.has_value()) {
            mErrorPointer = pointer;
            mLastError = std::format("{}: {}", pointer, support::failure_text({}, result.get_error().message()));
            return false;
        }
        mLastError.clear();
        return true;
#else
        (void) context;
        (void) group;
        (void) field;
        (void) value;
        mErrorPointer.clear();
        mLastError = "the renderer is not in this build";
        return false;
#endif
    }

    void project_settings_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_window(settings_window::SIZE);
    }

    void project_settings_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mFieldsDrawn = 0;
        mFocused = kit::window_focused();
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        const engine::project *project = context.project();
        if (project == nullptr) {
            end_edit();
            if (shell.begin_content()) {
                (void) kit::empty_state(NO_PROJECT_KEY, {.text = "No project is open"});
            }
            return;
        }
        const core::json::document file = project->to_json();
        const settings_page *page = mWindow->begin(shell, PAGES, [&](const settings_page &candidate) {
            return match_page(context, candidate.key, file);
        });
        mEditSeen = false;
        if (page != nullptr) {
            kit::property_grid grid(GRID_KEY, {.page = true});
            mLists->begin(context);
            draw_page(context, grid, page->key, page->title, file);
            mLists->end(context, grid);
        }
        if (mFiles->draw(context)) {
            ++mEditsSent;
            mErrorPointer.clear();
            mLastError.clear();
        }
        if (!mEditSeen) {
            // The dragged field stopped being drawn (another page shows, its member went): its edit ends with it.
            end_edit();
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    settings_match project_settings_panel::match_member(std::string_view section, std::string_view key) const {
        if (section == "ui" && key == "registry") {
            return mWindow->match_row(
              {"Registry", "ui.registry", "Generate UI", ui_settings::RECOMPILE, "Start screen"},
              help::setting_text(section, key)
            );
        }
        return mWindow->match_row(
          {label_of(section, key), file_key(section, key)}, help::setting_text(section, key)
        );
    }

    bool project_settings_panel::shows(std::string_view section, std::string_view key) const {
        return !mWindow->narrowed() || match_member(section, key) != settings_match::NONE;
    }

    std::string project_settings_panel::group_key(std::string_view key) const {
        // A search opens the groups that hold a match, and leaves what the person opened or closed alone.
        return mWindow->narrowed() ? std::format("found/{}", key) : std::string(key);
    }

    settings_match project_settings_panel::match_render_default(
      const editor_context &context,
      usize group,
      const core::json::value &stored
    ) const {
        settings_match best = settings_match::NONE;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto settingsGroup = static_cast<renderer::render_settings_group>(group);
        best = match_default_group(*mWindow, settingsGroup);
        const renderer::render_settings &live = context.engine_context().renderDefaults->get();
        const core::json::value storedGroup = stored[renderer::to_string(settingsGroup)];
        const group_view view = group_of(live, settingsGroup);
        if (view.type == nullptr) {
            return best;
        }
        for (const core::reflect::field_info &field : view.type->fields) {
            if (has_default_row(live, storedGroup, settingsGroup, field)) {
                best = std::max(best, match_default_field(*mWindow, settingsGroup, *view.type, field));
            }
        }
#else
        (void) context;
        (void) group;
        (void) stored;
#endif
        return best;
    }

    settings_match project_settings_panel::match_text_limits() const {
        return std::max(mWindow->match_section({TEXT_LIMITS_TITLE}), match_member("ui", "text"));
    }

    settings_match project_settings_panel::match_page(
      const editor_context &context,
      std::string_view page,
      const core::json::document &file
    ) const {
        settings_match best = settings_match::NONE;
        const auto add = [&best](settings_match match) {
            best = std::max(best, match);
        };
        if (page == PROJECT_SECTION_KEY) {
            add(match_member({}, FOLDER_KEY));
            add(match_member({}, ICON_KEY));
            for (const std::string_view key : PROJECT_MEMBERS) {
                add(match_member({}, key));
            }
            for (const std::string_view key : ABOUT_MEMBERS) {
                add(match_member({}, key));
            }
            return best;
        }
        const engine::project_description &description = context.project()->description();
        if (page == LAYERS_PAGE) {
            add(mWindow->match_section({"Object Layers", "Collision Layers"}));
            add(mWindow->match_row({"Collides With"}, {}));
            add(match_member({}, "layers"));
            add(match_member(EXTENSIONS_SECTION, PHYSICS_LAYERS_KEY));
            for (const std::string &name : description.layers) {
                add(mWindow->match_row({name}, {}));
            }
            const core::result<project_lists> lists = project_lists::read(description);
            if (lists.has_value()) {
                for (const std::string &name : lists.value().collisions) {
                    add(mWindow->match_row({name}, {}));
                }
            }
            return best;
        }
        if (page == "window") {
            // Its row is there without the key in the file, showing the project's name.
            add(match_member(page, "title"));
        }
        const core::json::value members = file.root()[page];
        const bool renderDefaults = draws_render_defaults(context, page);
        for (const auto [key, item] : members.members()) {
            if (!has_own_row(page, key, item, renderDefaults)) {
                continue;
            }
            add(match_member(page, key));
            if (page == "ui" && key == "text") {
                add(match_text_limits());
                for (const auto [limit, value] : item.members()) {
                    (void) value;
                    add(match_member(TEXT_SECTION, limit));
                }
            }
        }
        if (page == "audio") {
            add(match_sound_groups(context));
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (renderDefaults) {
            for (usize group = 0; group < renderer::SETTINGS_GROUP_COUNT; ++group) {
                add(match_render_default(context, group, members[DEFAULTS_KEY]));
            }
        }
#endif
        return best;
    }

    settings_match project_settings_panel::match_sound_groups(const editor_context &context) const {
        settings_match best = std::max(mWindow->match_section({"Sound Groups"}), match_member("audio", "groups"));
        for (const auto &group : context.project()->description().audio.groups) {
            best = std::max(best, mWindow->match_row({group.name}, {}));
        }
        return best;
    }

    void project_settings_panel::draw_page(
      editor_context &context,
      kit::property_grid &grid,
      std::string_view page,
      std::string_view title,
      const core::json::document &file
    ) {
        if (page == PROJECT_SECTION_KEY) {
            draw_project_section(context, grid, file);
            return;
        }
        if (page == LAYERS_PAGE) {
            mLists->draw_layers(grid);
            return;
        }
        draw_section(context, grid, page, title, file.root()[page]);
        if (page == "audio" && (!mWindow->narrowed() || match_sound_groups(context) != settings_match::NONE)) {
            mLists->draw_sound_groups(grid);
        }
        if (page == EXTENSIONS_SECTION && file.root().contains(RUNTIME_SECTION) && !mWindow->narrowed()) {
            // An exported game's list.
            draw_section(context, grid, RUNTIME_SECTION, "Runtime Components", file.root()[RUNTIME_SECTION]);
        }
    }

    void project_settings_panel::draw_project_section(
      editor_context &context,
      kit::property_grid &grid,
      const core::json::document &file
    ) {
        const engine::project *project = context.project();
        kit::property_section section(grid, PROJECT_SECTION_KEY, {.title = "Project"});
        for (const std::string_view key : PROJECT_MEMBERS) {
            if (shows({}, key)) {
                draw_row(context, section, {}, key, file.root()[key], true);
            }
        }
        if (shows({}, ICON_KEY)) {
            section.subheading("Icon");
            draw_icon(context, section);
        }
        const bool about = shows({}, FOLDER_KEY) ||
          std::any_of(ABOUT_MEMBERS.begin(), ABOUT_MEMBERS.end(), [this](std::string_view key) {
              return shows({}, key);
          });
        if (!about) {
            return;
        }
        section.subheading("About This Project");
        if (shows({}, FOLDER_KEY)) {
            const std::string label = label_of({}, FOLDER_KEY);
            const std::string_view hint = help::setting_text({}, FOLDER_KEY);
            const kit::property_row row(section, field_pointer({}, FOLDER_KEY), {.label = label, .hint = hint});
            draw_read_only(row, support::native_path_text(project->root_directory()), kit::type_role::MONO);
            ++mFieldsDrawn;
        }
        for (const std::string_view key : ABOUT_MEMBERS) {
            if (!shows({}, key)) {
                continue;
            }
            const std::string label = label_of({}, key);
            const kit::property_row row(
              section, field_pointer({}, key), {.label = label, .hint = help::setting_text({}, key)}
            );
            const std::string_view value = file.root()[key].as_string();
            if (key == "engine_version") {
                draw_read_only(row, std::format("Conjure {}", value));
            } else {
                draw_read_only(row, value, kit::type_role::MONO);
            }
            draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, key);
            ++mFieldsDrawn;
        }
    }

    void project_settings_panel::draw_icon(editor_context &context, kit::property_section &section) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const kit::id_scope scope(ICON_KEY);
        const auto px = [&tokens](f32 value) {
            return std::round(value * tokens.scale);
        };
        // Read before a button changes the project.
        const std::string path = context.project()->description().icon;
        const f32 large = px(ICON_LARGE);
        const project_icon_look look =
          mIcon->show(context, path, static_cast<u32>(std::ceil(large * kit::framebuffer_scale().x)));
        constexpr std::string_view CAPTION = "Used for the start screen and exported game";
        const f32 width = section.header().width() - 2.0f * tokens.px(kit::metric::PAD_CONTROL);
        const f32 room = std::max(1.0f, width - large - px(ICON_COLUMN_GAP));
        const bool wrap = kit::cuts_text(kit.metrics().measure(kit::type_role::BODY, CAPTION).x, room);
        const f32 extra = wrap ? px(ICON_LINE) : 0.0f;
        const kit::rect area = section.place(math::vec2(0.0f, px(ICON_HEIGHT) + extra));
        const auto picture = [&](std::string_view key, f32 side, const math::vec2 &corner) {
            const kit::rect box = kit::rect::at(corner, math::vec2(side));
            const kit::widget_scope block(key, box, ICON_PICTURE);
            const f32 radius = ICON_ROUNDING[mIconShape] * side;
            if (path.empty()) {
                // As the start screen shows the project.
                draw_project_icon(block.paint(), box, 0, false, radius);
            } else if (look.texture != 0) {
                block.paint().image(look.texture, box, math::vec2(0.0f), math::vec2(1.0f), radius);
            } else {
                block.paint().fill(box, kit::colour_token::SUNKEN, radius);
            }
        };
        picture("icon_128", large, math::vec2(area.min.x, area.max.y - large));

        // The column beside it, from the top: the small sizes, what the icon is for, the buttons, and the shape.
        const f32 left = area.min.x + large + px(ICON_COLUMN_GAP);
        const f32 gap = px(ICON_GAP);
        f32 x = left;
        f32 y = area.min.y + px(ICON_SMALL.front());
        constexpr std::array<std::string_view, 3> SMALL_KEYS = {"icon_48", "icon_32", "icon_16"};
        for (usize index = 0; index < ICON_SMALL.size(); ++index) {
            const f32 side = px(ICON_SMALL[index]);
            picture(SMALL_KEYS[index], side, math::vec2(x, y - side));
            x += side + gap;
        }
        y += gap;
        const kit::rect line = kit::rect::at(math::vec2(left, y), math::vec2(room, px(ICON_LINE) + extra));
        support::cut_paragraph("icon_caption", CAPTION, line, wrap ? 2u : 1u, kit::colour_token::MUTED);
        y = line.max.y + gap;

        const kit::button_props choose = {.label = "Choose Picture..."};
        const kit::button_props own = {.label = "Use Conjure Icon"};
        const f32 height = px(ICON_BUTTON);
        const kit::rect chooseArea = kit::rect::at(
          math::vec2(left, y), math::vec2(kit::measure(choose, kit.metrics(), tokens).x, height)
        );
        const bool choosing = kit::button("choose_picture", choose, chooseArea);
        (void) kit::tooltip(help::setting_text({}, ICON_KEY));
        const kit::rect ownArea = kit::rect::at(
          math::vec2(chooseArea.max.x + px(ICON_BUTTON_GAP), y),
          math::vec2(kit::measure(own, kit.metrics(), tokens).x, height)
        );
        bool useOwn = false;
        {
            const kit::disabled_scope same(path.empty());
            useOwn = kit::button("use_conjure_icon", own, ownArea);
        }
        y = chooseArea.max.y + gap;

        constexpr std::string_view PREVIEW = "Preview";
        const math::vec2 words = kit.metrics().measure(kit::type_role::BODY, PREVIEW);
        const math::vec2 wordsAt(left, y + std::round((height - words.y) * 0.5f));
        kit::label({PREVIEW, kit::type_role::BODY, kit::colour_token::MUTED}, kit::rect::at(wordsAt, words));
        const kit::rect shapeArea = kit::rect::at(
          math::vec2(left + std::ceil(words.x) + px(8.0f), y), math::vec2(px(ICON_SHAPE_WIDTH), height)
        );
        (void) kit::enum_field("icon_shape", mIconShape, {.names = ICON_SHAPES}, shapeArea);
        ++mFieldsDrawn;

        const std::string pointer = field_pointer({}, ICON_KEY);
        if (look.missing) {
            support::section_note(section, std::format("There is no picture at {}.", path), kit::colour_token::ERR);
        }
        if (!mLastError.empty() && mErrorPointer == pointer) {
            support::section_note(section, refusal_note(mLastError, mErrorPointer), kit::colour_token::ERR);
        }
        // The start screen shows projects that aren't open, so it reads the picture's own file and nothing else.
        const std::optional<std::string> picked =
          asset_fields(context).replacement(asset_picker::TEXTURE, {}, chooseArea, choosing, true);
        if (useOwn) {
            (void) apply_setting(context, {}, ICON_KEY, core::json::init_value(std::string_view()).to_document());
        } else if (picked.has_value() && context.asset_database() != nullptr) {
            const auto id = core::uuid::parse(*picked);
            const auto chosen = id.has_value() ? context.asset_database()->asset_path_of(*id) : std::nullopt;
            if (chosen.has_value()) {
                (void) apply_setting(context, {}, ICON_KEY, core::json::init_value(*chosen).to_document());
            }
        }
    }

    void project_settings_panel::draw_section(
      editor_context &context,
      kit::property_grid &grid,
      std::string_view section,
      std::string_view title,
      const core::json::value &members
    ) {
        kit::property_section body(grid, section, {.title = title});
        if (members.is_array()) {
            const std::string_view hint = help::setting_text(section, {});
            for (usize index = 0; index < members.size(); ++index) {
                const std::string label = std::to_string(index);
                const kit::property_row row(body, field_pointer(section, label), {.label = label, .hint = hint});
                draw_read_only(row, display_text(members[index]));
                const std::string name = std::format("{}[{}]", section, index);
                draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, name);
                ++mFieldsDrawn;
            }
            return;
        }
        const bool editable = section != EXTENSIONS_SECTION;
        usize entries = 0;
        if (section == "window" && !members.contains("title") && shows(section, "title")) {
            const auto inherited = core::json::init_value(context.project()->game_name()).to_document();
            draw_row(context, body, section, "title", inherited.root(), editable);
        }
        // The rendering defaults are no read-only object while the renderer publishes them: after the engine keys,
        // a group per settings group, a row per reflected field.
        const bool renderDefaults = draws_render_defaults(context, section);
        for (const auto [key, item] : members.members()) {
            if (!has_own_row(section, key, item, renderDefaults)) {
                continue;
            }
            ++entries;
            if (section == "ui" && key == "text") {
                draw_text_limits(context, body, item);
                continue;
            }
            if (!shows(section, key)) {
                continue;
            }
            if (section == "assets" && key == "always_include") {
                draw_includes(context, body, item);
                continue;
            }
            const bool registry = section == "ui" && key == "registry";
            if (registry) {
                mUi->read(context);
            }
            draw_row(context, body, section, key, item, editable);
            if (registry) {
                mUi->below(context, body);
            }
        }
        if (renderDefaults) {
            draw_render_defaults(context, body, members[DEFAULTS_KEY]);
        } else if (entries == 0) {
            // A page without a member (no module's extension) says so as an empty list member does.
            const kit::property_row row(body, field_pointer(section, EMPTY_ROW_KEY), {});
            draw_read_only(row, EMPTY_TEXT);
        }
    }

    void project_settings_panel::draw_text_limits(
      editor_context &context,
      kit::property_section &section,
      const core::json::value &stored
    ) {
        const bool both = match_text_limits() != settings_match::NONE;
        bool titled = false;
        for (const auto [key, item] : stored.members()) {
            if (!both && !shows(TEXT_SECTION, key)) {
                continue;
            }
            if (!titled) {
                section.subheading(TEXT_LIMITS_TITLE);
                titled = true;
            }
            draw_row(context, section, TEXT_SECTION, key, item, true);
        }
    }

    void project_settings_panel::draw_includes(
      editor_context &context,
      kit::property_section &section,
      const core::json::value &stored
    ) {
        constexpr std::string_view POINTER = "/assets/always_include";
        constexpr std::string_view NAME = "assets.always_include";
        const std::string_view hint = help::setting_text("assets", "always_include");
        const kit::property_group group(section, group_key("always_include"), {
          .label = label_of("assets", "always_include"),
          .hint = hint,
          .defaultOpen = true,
          .canAdd = true,
          .addLabel = "Add Files...",
          .actionScope = POINTER,
        });
        if (group.added()) {
            mFiles->request(context);
        }
        draw_copy_name_menu(group.menu_requested(), COPY_SETTING_NAME_ITEM, NAME);
        if (const auto feedback = mFiles->feedback(context); !feedback.empty()) {
            const f32 left = section.header().min.x + kit::require_kit().tokens().px(kit::metric::PAD_CONTROL);
            support::section_note(section, feedback, kit::colour_token::ONLINE, "check.tick", left);
        }
        if (!group.open()) {
            return;
        }
        // Only an outside change or a shift in indices invalidates an open row menu or edit.
        // Committing the previous field must leave the field just clicked in the same session.
        const bool sameRows = std::equal(
          stored.begin(), stored.end(), mIncludeRows.begin(), mIncludeRows.end(),
          [](const core::json::value &value, const std::string &path) { return value.as_string() == path; }
        );
        if (!sameRows) {
            ++mIncludeGeneration;
            mIncludeRows.clear();
            mIncludeRows.reserve(stored.size());
            for (const auto value : stored) {
                mIncludeRows.emplace_back(value.as_string());
            }
        }
        const auto *database = context.asset_database();
        const auto dragged = kit::dragged_tile();
        std::optional<std::string> dropPath = {};
        if (database != nullptr && dragged.has_value()) {
            const auto id = core::uuid::parse(*dragged);
            if (id.has_value() && database->status_of(*id) != assets::asset_record_status::MISSING_SOURCE) {
                dropPath = database->asset_path_of(*id);
            }
        }

        // The blank last slot is also the drop target for an empty list. Draw from the frame's snapshot and
        // apply at most one change, after all rows have finished using it.
        enum class action : u8 {
            NONE,
            SET,
            UP,
            DOWN,
            REMOVE
        };
        action change = action::NONE;
        usize position = 0;
        std::string replacement = {};
        const usize count = stored.size();
        for (usize index = 0; index <= count; ++index) {
            const bool append = index == count;
            // The blank slot always means append to the current list. It never holds a stale index.
            std::optional<kit::id_scope> rows = {};
            if (!append) {
                rows.emplace(mIncludeGeneration);
            }
            const std::string pointer = append ? std::string(POINTER) : std::format("{}/{}", POINTER, index);
            const std::string label = append ? "Add asset" : std::format("Asset {}", index + 1);
            std::string path = append ? std::string() : std::string(stored[index].as_string());
            kit::asset_slot_props props = {};
            props.icon = look_of_asset({}).icon;
            props.placeholder = "Drop an asset or type its path";
            props.takesDrop = dropPath.has_value();
            props.refusal = "Choose an asset with a file.";
            if (!append && database != nullptr) {
                const auto id = database->find_by_path(path);
                if (const auto record = id ? database->find(*id) : std::nullopt) {
                    props.icon = look_of_asset(asset_type_of_importer(record->importerId)).icon;
                }
                props.missing =
                  !id.has_value() || database->status_of(*id) == assets::asset_record_status::MISSING_SOURCE;
            }
            const std::string_view prefix = props.missing ? "Missing file " : "";
            const std::string rowHint = append ? std::string(hint)
              : std::format("{}{}\nRight-click to move or remove this entry.", prefix, path);
            const kit::property_row row(section, pointer, {.label = label, .hint = rowHint});
            ++mFieldsDrawn;
            auto field = row.line(0);
            bool removed = false;
            if (!append) {
                const auto &tokens = kit::require_kit().tokens();
                auto bin = field;
                bin.min.x = std::max(field.min.x, field.max.x - kit::popup_px(26.0f, tokens));
                field.max.x = std::max(field.min.x, bin.min.x - tokens.px(kit::metric::GAP_ROW));
                removed = support::bin_button("slot_clear", "Remove From List", bin);
            }
            const auto changeMade = asset_fields(context).draw(
              VALUE_KEY, path, props, field, {.path = true, .revision = mIncludeGeneration, .separateClear = !append}
            );
            if (removed || (changeMade == asset_picker::change::CLEARED && !append)) {
                change = action::REMOVE;
                position = index;
            } else if (changeMade != asset_picker::change::NONE) {
                const bool dropped = dragged && dropPath && path == *dragged;
                if (dropped) {
                    path = *dropPath;
                }
                const bool picked = dropped || changeMade == asset_picker::change::PICKED;
                if (picked && std::any_of(stored.begin(), stored.end(), [&](const core::json::value &item) {
                    return item.as_string() == path;
                })) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "'{}' is already in Always Export.", path);
                } else {
                    change = action::SET;
                    position = index;
                    replacement = std::move(path);
                }
            }
            if (append) {
                draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, NAME);
                continue;
            }
            constexpr std::string_view MENU = "include_menu";
            if (row.menu_requested()) {
                kit::open_popup(MENU);
            }
            const kit::context_menu menu(MENU, {.target = kit::context_target::NONE});
            if (menu.open()) {
                if (kit::menu_item("Move up", {.label = "Move up", .enabled = index > 0})) {
                    change = action::UP;
                    position = index;
                }
                if (kit::menu_item("Move down", {.label = "Move down", .enabled = index + 1 < count})) {
                    change = action::DOWN;
                    position = index;
                }
                if (kit::menu_item("Remove", {.label = "Remove"})) {
                    change = action::REMOVE;
                    position = index;
                }
                copy_name_item(COPY_SETTING_NAME_ITEM, std::format("{}[{}]", NAME, index));
            }
        }
        if (change != action::NONE) {
            const auto current = context.project()->to_json();
            if (current.at_pointer(POINTER) != stored) {
                mErrorPointer = POINTER;
                mLastError = "Always Export changed. Make the edit again on the current list.";
            } else {
                auto paths = context.project()->description().alwaysInclude;
                if (change == action::REMOVE) {
                    paths.erase(paths.begin() + static_cast<std::ptrdiff_t>(position));
                } else if (change == action::UP || change == action::DOWN) {
                    std::swap(paths[position], paths[change == action::UP ? position - 1 : position + 1]);
                } else if (position == count) {
                    paths.push_back(std::move(replacement));
                } else {
                    paths[position] = std::move(replacement);
                }
                auto list = core::json::document::array();
                for (const auto &path : paths) {
                    list.push_back(path);
                }
                if (apply_setting(context, "assets", "always_include", list)) {
                    // Keep the paths as the loader normalized them, including a newly typed path.
                    mIncludeRows = context.project()->description().alwaysInclude;
                    if (change != action::SET) {
                        ++mIncludeGeneration;
                    }
                }
            }
        }
        if (mErrorPointer == POINTER && !mLastError.empty()) {
            support::section_note(section, refusal_note(mLastError, mErrorPointer), kit::colour_token::ERR);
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
        if (editable && stored.is_object() && !(sectionKey == "rendering" && key == DEFAULTS_KEY)) {
            const std::string label = label_of(sectionKey, key);
            const kit::property_group group(section, group_key(pointer), {
              .label = label,
              .hint = help::setting_text(sectionKey, key),
              .defaultOpen = true,
            });
            draw_copy_name_menu(group.menu_requested(), COPY_SETTING_NAME_ITEM, file_key(sectionKey, key));
            if (group.open()) {
                for (const auto [child, item] : stored.members()) {
                    draw_row(context, section, std::string_view(pointer).substr(1), child, item, true);
                }
            }
            return;
        }
        {
            // The label in sentence words ("Max fixed steps per frame"); the row's tooltip says what the setting does,
            // and its menu copies the member's name in the file ("time.max_fixed_steps_per_frame").
            const std::string label = label_of(sectionKey, key);
            const std::string_view text = help::setting_text(sectionKey, key);
            // A list or an object of the engine's settings has no field here (vectors have).
            const bool listed = (stored.is_array() || stored.is_object()) && !is_vector(stored);
            std::string hint = editable && listed ? with_edit_hint(text) : std::string(text);
            if (const auto *field = text_field_of(sectionKey, key)) {
                const engine::ui_text_settings defaults = {};
                const bool memory = field->member == &engine::ui_text_settings::dynamicPoolPages;
                const f64 unit = memory ? TEXT_PAGES_PER_MB : 1.0;
                hint = std::format(
                  "{} From {} to {}{}. The default is {}. Applies when the project opens next.",
                  text,
                  static_cast<f64>(field->minimum) / unit,
                  static_cast<f64>(field->maximum) / unit,
                  memory ? " MB" : "",
                  static_cast<f64>(defaults.*field->member) / unit
                );
            }
            // An asset's slot shows its name: over it the tooltip has the whole path too.
            std::string valueHint = {};
            if (editable && !asset_setting_of(sectionKey, key).type.empty() && !stored.as_string().empty()) {
                valueHint = std::format("{}\n{}", stored.as_string(), hint);
            }
            kit::property_row row(section, pointer, {
              .label = label,
              .hint = hint,
              .valuesHint = valueHint,
              .lines = sectionKey == "ui" && key == "registry" ? ui_settings::lines_of(section.values_width()) : 1,
            });
            if (editable) {
                draw_field(context, row, sectionKey, key, label, stored);
            } else {
                draw_read_only(row, display_text(stored));
            }
            draw_copy_name_menu(row.menu_requested(), COPY_SETTING_NAME_ITEM, file_key(sectionKey, key));
            ++mFieldsDrawn;
        }
        if (!mLastError.empty() && mErrorPointer == pointer) {
            // Under the row it is about: the edit was refused and the stored value stayed. Wrapped, so it is read
            // whole.
            support::section_note(section, refusal_note(mLastError, mErrorPointer), kit::colour_token::ERR);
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
            const kit::rect field = setting_slot(row, CHOICE_WIDTH);
            if (kit::enum_field(VALUE_KEY, selected, props, field).committed && selected < names.size()) {
                const std::string option(names[selected]);
                (void) apply_setting(context, section, key, core::json::init_value(option).to_document());
            }
            return;
        }
        if (current.is_string()) {
            // A text field writes its value only when its edit is committed.
            std::string text(current.as_string());
            const asset_setting asset = asset_setting_of(section, key);
            bool committed = false;
            const bool isShort = section.empty() && key == "version";
            kit::rect field = setting_slot(row, isShort ? SHORT_TEXT_WIDTH : TEXT_WIDTH);
            const bool registry = section == "ui" && key == "registry";
            if (registry) {
                const auto &tokens = kit::require_kit().tokens();
                if (!ui_settings::button_below(slot.width())) {
                    const f32 button = ui_settings::BUTTON_WIDTH * tokens.scale + tokens.px(kit::metric::GAP_ROW);
                    field.max.x = std::min(field.max.x, slot.max.x - button);
                }
                mUi->left = field.min.x;
            }
            if (!asset.type.empty()) {
                // The asset by its name, as its tile has it. An edit starts from the path, which is what is stored.
                const std::string_view icon = look_of_asset(asset.type).icon;
                const kit::asset_slot_props props = {
                  .icon = icon,
                  .display = asset_tile_caption(current.as_string(), icon),
                  .placeholder = "None",
                  .refusal = asset.refusal,
                };
                const auto edit = asset_fields(context).draw(
                  VALUE_KEY, text, props, field, {.type = asset.type, .path = true}
                );
                committed = edit != asset_picker::change::NONE;
                if (registry) {
                    mUi->beside(context, row, field.max.x);
                }
            } else {
                committed = kit::text_field(VALUE_KEY, text, {}, field).committed;
            }
            if (committed) {
                (void) apply_setting(context, section, key, core::json::init_value(text).to_document());
            }
            return;
        }
        const std::string_view unit = unit_of(section, key);
        const kit::rect field = setting_slot(row, NUMBER_WIDTH);
        if (const auto *limits = text_field_of(section, key);
            limits != nullptr && limits->member == &engine::ui_text_settings::dynamicPoolPages && current.is_number()) {
            // The file counts pages of letters, which say nothing to a person: megabytes here, whole pages there.
            f64 megabytes = static_cast<f64>(current.as_i64()) / TEXT_PAGES_PER_MB;
            const kit::number_field_props props = {
              .speed = 1.0 / TEXT_PAGES_PER_MB,
              .minimum = static_cast<f64>(limits->minimum) / TEXT_PAGES_PER_MB,
              .maximum = static_cast<f64>(limits->maximum) / TEXT_PAGES_PER_MB,
              .unit = "MB",
            };
            const kit::edit_result edit = kit::number_field(VALUE_KEY, megabytes, props, field);
            const i64 pages = std::llround(megabytes * TEXT_PAGES_PER_MB);
            const core::json::document edited = core::json::init_value(pages).to_document();
            if (track_number_edit(edit, pointer, edited)) {
                (void) apply_setting(context, section, key, edited);
            }
            return;
        }
        if (current.is_number() && current.is_integer()) {
            i64 number = current.as_i64();
            kit::number_field_props props = {.speed = INTEGER_SPEED, .unit = unit};
            if (const auto *limits = text_field_of(section, key)) {
                props.minimum = limits->minimum;
                props.maximum = limits->maximum;
            }
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, field);
            const core::json::document edited = core::json::init_value(number).to_document();
            if (track_number_edit(edit, pointer, edited)) {
                (void) apply_setting(context, section, key, edited);
            }
            return;
        }
        if (current.is_number()) {
            f64 number = current.as_f64();
            const kit::number_field_props props = {.speed = PROJECT_SETTINGS_PANEL_FLOAT_SPEED, .unit = unit};
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, field);
            const core::json::document edited = core::json::init_value(number).to_document();
            if (track_number_edit(edit, pointer, edited)) {
                (void) apply_setting(context, section, key, edited);
            }
            return;
        }
        if (is_vector(current)) {
            const bool size = current.size() == 2;      // in whole steps, as the window's are
            std::array<f32, 3> vector = {current[0].as_f32(), current[1].as_f32(), size ? 0.0f : current[2].as_f32()};
            const std::span<f32> shown = std::span<f32>(vector).first(current.size());
            const kit::vector_field_props props = {
              .number = {.speed = size ? INTEGER_SPEED : PROJECT_SETTINGS_PANEL_FLOAT_SPEED}
            };
            const kit::edit_result edit =
              kit::vector_field(VALUE_KEY, shown, props, setting_slot(row, TEXT_WIDTH));
            const core::json::document edited = size ? core::json::array({vector[0], vector[1]})
                                                     : core::json::array({vector[0], vector[1], vector[2]});
            if (track_number_edit(edit, pointer, edited)) {
                (void) apply_setting(context, section, key, edited);
            }
            return;
        }
        draw_read_only(row, display_text(current));
    }

    void project_settings_panel::draw_read_only(
      const kit::property_row &row,
      std::string_view text,
      kit::type_role role
    ) {
        // Text, not a field: nothing here takes an edit. A value the slot cuts shows whole while the pointer rests on
        // it.
        const kit::rect slot = row.line(0);
        kit::label({.text = text, .role = role, .colour = kit::colour_token::MUTED}, slot);
        if (kit::require_kit().metrics().measure(role, text).x > slot.width()) {
            (void) kit::tooltip(text);
        }
    }

    bool project_settings_panel::draws_render_defaults(const editor_context &context, std::string_view section) const {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return section == RENDERING_SECTION && context.engine_context().renderDefaults != nullptr;
#else
        (void) context;
        (void) section;
        return false;
#endif
    }

    void project_settings_panel::draw_render_defaults(
      editor_context &context,
      kit::property_section &section,
      const core::json::value &stored
    ) {
        refresh_defaults_problems(stored);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::render_settings &live = context.engine_context().renderDefaults->get();
        const renderer::render_settings engineDefaults = {};
        const std::string defaultsName = file_key(RENDERING_SECTION, DEFAULTS_KEY);
        draw_defaults_notes(section, defaults_pointer(), false);
        for (usize index = 0; index < renderer::SETTINGS_GROUP_COUNT; ++index) {
            const renderer::render_settings_group group = static_cast<renderer::render_settings_group>(index);
            const std::string_view groupKey = renderer::to_string(group);
            if (mWindow->narrowed() && match_render_default(context, index, stored) == settings_match::NONE) {
                continue;
            }
            const kit::property_group_props bodyProps = {
              .label = GROUP_TITLES[index],
              .hint = help::setting_text(defaultsName, groupKey),
              .defaultOpen = mWindow->narrowed() || group == renderer::render_settings_group::ANTI_ALIASING,
            };
            const kit::property_group body(section, group_key(groupKey), bodyProps);
            const bool wholeGroup =
              !mWindow->narrowed() || match_default_group(*mWindow, group) != settings_match::NONE;
            draw_copy_name_menu(body.menu_requested(), COPY_SETTING_NAME_ITEM, file_key(defaultsName, groupKey));
            draw_defaults_notes(section, defaults_pointer(groupKey), false);
            const group_view view = group_of(live, group);
            if (!body.open() || view.type == nullptr) {
                continue;
            }
            // Every reflected field has a row, whether the file has its key or not, showing the value in effect.
            const core::json::document values = reflected_group(live, group);
            const core::json::document defaultValues = reflected_group(engineDefaults, group);
            const core::json::value storedGroup = stored[groupKey];
            for (const core::reflect::field_info &field : view.type->fields) {
                const bool shown =
                  wholeGroup || match_default_field(*mWindow, group, *view.type, field) != settings_match::NONE;
                if (!shown || !has_default_row(live, storedGroup, group, field)) {
                    continue;
                }
                default_row row = {};
                row.group = group;
                row.field = &field;
                row.help = help::field_text(*view.type, field);
                row.groupKey = groupKey;
                row.fileKey = file_key_of(group, field.name);
                row.pointer = defaults_pointer(groupKey, row.fileKey);
                row.label = default_label_of(group, field.name);
                row.live = values.root()[field.name];
                row.inFile = storedGroup.contains(row.fileKey);
                const core::json::document engineLeaf =
                  renderer::render_setting_leaf_to_json(group, field.name, defaultValues.root()[field.name]);
                row.engineDefault = shown_value_text(group, field, engineLeaf.root()[groupKey][row.fileKey]);
                draw_default_row(context, section, row);
            }
        }
#else
        (void) context;
        (void) section;
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    void project_settings_panel::draw_default_row(
      editor_context &context,
      kit::property_section &section,
      const default_row &row
    ) {
        // The row ends with this block, before its notes, which the section draws under it.
        {
            // The setting's help, then the engine's default while the file has no key (the value shown is then that
            // default).
            std::string hint = std::string(row.help);
            const bool msaa = is_msaa_row(row.group, row.field->name);
            if (msaa && (msaa_counts_here(context) & ALL_MSAA_COUNTS) != ALL_MSAA_COUNTS) {
                // Why some counts are greyed: this machine lacks them, and the file can still name them.
                hint += '\n';
                hint += MSAA_LIMIT_HINT;
            }
            if (!row.inFile) {
                hint += std::format("\nThis is the engine's default: {}.", row.engineDefault);
            }
            const kit::property_row_props props = {.label = row.label, .hint = hint};
            const kit::property_row propertyRow(section, row.pointer, props);
            draw_default_field(context, row, propertyRow);
            ++mFieldsDrawn;
            if (propertyRow.menu_requested()) {
                kit::open_popup(DEFAULTS_ROW_MENU_KEY);
            }
            const kit::context_menu menu(DEFAULTS_ROW_MENU_KEY, {.target = kit::context_target::NONE});
            if (menu.open()) {
                if (row.inFile && kit::menu_item(ENGINE_DEFAULT_ITEM, {.label = ENGINE_DEFAULT_ITEM})) {
                    // Back to the engine's default without remembering the number. The key leaves the file (a null
                    // leaf, which the merge patch removes), one undo entry.
                    const core::json::document engineDefault = core::json::init_value(nullptr).to_document();
                    (void) apply_render_default(context, row.groupKey, row.field->name, engineDefault);
                }
                const std::string name = std::format("rendering.defaults.{}.{}", row.groupKey, row.fileKey);
                copy_name_item(COPY_SETTING_NAME_ITEM, name);
            }
        }
        draw_defaults_notes(section, row.pointer, true);
    }

    void project_settings_panel::draw_default_field(
      editor_context &context,
      const default_row &row,
      const kit::property_row &propertyRow
    ) {
        const core::reflect::field_info &field = *row.field;
        const bool held = mEditPointer == row.pointer;
        mEditSeen = mEditSeen || held;
        const core::json::value current = held ? mEditValue.root() : row.live;
        const kit::rect slot = propertyRow.line(0);
        const kit::rect choiceSlot = setting_slot(propertyRow, CHOICE_WIDTH);
        const kit::rect numberSlot = setting_slot(propertyRow, NUMBER_WIDTH);
        if (is_msaa_row(row.group, field.name)) {
            // Off, 2x, 4x or 8x: the count sends at once, as any choice does. The counts this machine cannot render
            // are greyed; the count in effect shows, whichever it is.
            const u64 count = current.as_u64(1);
            const auto found = std::find(MSAA_COUNTS.begin(), MSAA_COUNTS.end(), count);
            usize selected = static_cast<usize>(found - MSAA_COUNTS.begin());
            const std::string shown = std::to_string(count);
            const u32 here = msaa_counts_here(context);
            std::array<bool, MSAA_COUNTS.size()> enabled = {};
            for (usize index = 0; index < MSAA_COUNTS.size(); ++index) {
                enabled[index] = (here & MSAA_COUNTS[index]) != 0;
            }
            const kit::enum_field_props props = {.names = MSAA_NAMES, .enabled = enabled, .placeholder = shown};
            if (kit::enum_field(VALUE_KEY, selected, props, choiceSlot).committed && selected < MSAA_COUNTS.size()) {
                const core::json::document chosen = core::json::init_value(MSAA_COUNTS[selected]).to_document();
                (void) apply_render_default(context, row.groupKey, field.name, chosen);
            }
            return;
        }
        if (field.kind == core::reflect::field_kind::BOOL && current.is_bool()) {
            // A check box sends at once.
            const bool checked = current.as_bool();
            if (kit::checkbox(VALUE_KEY, {.checked = checked, .name = row.label}, slot)) {
                const core::json::document flipped = core::json::init_value(!checked).to_document();
                (void) apply_render_default(context, row.groupKey, field.name, flipped);
            }
            return;
        }
        if (field.kind == core::reflect::field_kind::ENUM && field.enumType != nullptr && current.is_string()) {
            // A choice sends at once, its enumerators in sentence words ("ACES fitted"), sent as reflection names them.
            std::vector<std::string_view> names = {};
            std::vector<std::string> labels = {};
            for (const std::pair<std::string, i64> &entry : field.enumType->values) {
                if (!is_offered(row.group, field, entry.second)) {
                    continue;
                }
                names.emplace_back(entry.first);
                labels.push_back(display::sentence_words(entry.first));
            }
            const std::vector<std::string_view> shown(labels.begin(), labels.end());
            const std::string_view text = current.as_string();
            const auto found = std::find_if(names.begin(), names.end(), [text](std::string_view name) {
                return core::str::iequals(name, text);
            });
            usize selected = static_cast<usize>(found - names.begin());
            const std::string placeholder = display::sentence_words(text);
            const kit::enum_field_props props = {.names = shown, .placeholder = placeholder};
            if (kit::enum_field(VALUE_KEY, selected, props, choiceSlot).committed && selected < names.size()) {
                const core::json::document chosen = core::json::init_value(names[selected]).to_document();
                (void) apply_render_default(context, row.groupKey, field.name, chosen);
            }
            return;
        }
        const f64 minimum = field.attributes.min.value_or(-std::numeric_limits<f64>::infinity());
        const f64 maximum = field.attributes.max.value_or(std::numeric_limits<f64>::infinity());
        if (field.kind == core::reflect::field_kind::F32 && current.is_number()) {
            // Sent when the edit is committed, the drag shown live meanwhile, as the file's other numbers are.
            f32 number = current.as_f32();
            const kit::number_field_props props = {
              .speed = PROJECT_SETTINGS_PANEL_FLOAT_SPEED,
              .minimum = minimum,
              .maximum = maximum,
            };
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, numberSlot);
            const core::json::document edited = core::json::init_value(decimal_f64(number)).to_document();
            if (track_number_edit(edit, row.pointer, edited)) {
                (void) apply_render_default(context, row.groupKey, field.name, edited);
            }
            return;
        }
        if (field.kind == core::reflect::field_kind::U32 && current.is_number()) {
            // The cascade count: whole steps.
            i64 number = current.as_i64();
            const kit::number_field_props props = {.speed = INTEGER_SPEED, .minimum = minimum, .maximum = maximum};
            const kit::edit_result edit = kit::number_field(VALUE_KEY, number, props, numberSlot);
            const core::json::document edited = core::json::init_value(number).to_document();
            if (track_number_edit(edit, row.pointer, edited)) {
                (void) apply_render_default(context, row.groupKey, field.name, edited);
            }
            return;
        }
        draw_read_only(propertyRow, display_text(current));
    }
#endif

    void project_settings_panel::refresh_defaults_problems(const core::json::value &stored) {
        // Read again only when the file's defaults changed (an edit, its undo, another project), not every frame.
        std::string source = stored.is_valid() ? core::json::document::from_value(stored).to_string(false) : "";
        if (source == mDefaultsSource) {
            return;
        }
        mDefaultsSource = std::move(source);
        mDefaultsProblems.clear();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // Where a problem can show: under its row, its group's header or the Defaults header. A path that is none of
        // them shows under the Defaults header, so none is lost.
        std::vector<std::string> places = {defaults_pointer()};
        const renderer::render_settings engineDefaults = {};
        for (usize index = 0; index < renderer::SETTINGS_GROUP_COUNT; ++index) {
            const renderer::render_settings_group group = static_cast<renderer::render_settings_group>(index);
            const std::string_view groupKey = renderer::to_string(group);
            places.push_back(defaults_pointer(groupKey));
            const group_view view = group_of(engineDefaults, group);
            if (view.type == nullptr) {
                continue;
            }
            for (const core::reflect::field_info &field : view.type->fields) {
                places.push_back(defaults_pointer(groupKey, file_key_of(group, field.name)));
            }
        }
        const renderer::render_settings_reading reading = renderer::read_render_settings(stored);
        for (const renderer::render_settings_problem &problem : reading.errors) {
            const std::string pointer = std::format("/{}", problem.path);
            const bool placed = std::find(places.begin(), places.end(), pointer) != places.end();
            mDefaultsProblems.push_back({
              .pointer = placed ? pointer : places.front(),
              .text = std::format("{}: {}", pointer, problem.reason),
            });
        }
#endif
    }

    void project_settings_panel::draw_defaults_notes(
      kit::property_section &section,
      std::string_view pointer,
      bool row
    ) {
        // Under the row it is about, as a refused edit's (which wins on its own row), or under a group's header or the
        // Defaults header: in the error colour, wrapped, so it is read whole.
        if (row && !mLastError.empty() && mErrorPointer == pointer) {
            support::section_note(section, refusal_note(mLastError, mErrorPointer), kit::colour_token::ERR);
            return;
        }
        for (const defaults_problem &problem : mDefaultsProblems) {
            if (problem.pointer != pointer) {
                continue;
            }
            support::section_note(section, problem.text, kit::colour_token::ERR);
            if (row) {
                // A row shows its first problem.
                return;
            }
        }
    }

    bool project_settings_panel::track_number_edit(
      const kit::edit_result &edit,
      std::string_view pointer,
      const core::json::document &value
    ) {
        // Held while it is dragged or typed, so the field shows it live; true once the edit is committed.
        if (edit.started || edit.changed) {
            hold_edit(pointer, core::json::document::from_value(value.root()));
        }
        if (edit.committed) {
            end_edit();
            return true;
        }
        if (edit.cancelled) {
            end_edit();
        }
        return false;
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
