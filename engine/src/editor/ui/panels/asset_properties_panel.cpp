#include "conjure/editor/ui/panels/asset_properties_panel.h"

#include "editor/core/commands/asset_usage.h"
#include "editor/core/import_facts.h"
#include "editor/core/import_help.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/asset_pictures.h"
#include "editor/ui/cooked_files.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/asset_drop.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/panels/import_changes.h"
#include "editor/ui/panels/material_properties.h"
#include "editor/ui/panels/model_tab.h"
#include "editor/ui/panels/picture_tab.h"
#include "editor/ui/panels/sound_tab.h"
#include "editor/ui/panels/sprite_sheet_window.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/platform/key.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
    #include "conjure/renderer/material_asset.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        using property_facts = std::vector<assets::import_fact>;

        // The job owns the paths and a lifetime-checked reader. The next selection can abandon the answer
        // immediately, even when the whole editor or the importer's module goes away during the read.
        struct property_read {
            std::optional<core::json::document> settings = std::nullopt;
            std::optional<property_facts> facts = std::nullopt;
            std::atomic<bool> ready = false;
        };

        [[nodiscard]] std::string_view property_fact(const property_facts &facts, std::string_view key) {
            for (const auto &fact : facts) {
                if (fact.key == key) {
                    return fact.text;
                }
            }
            return {};
        }

        [[nodiscard]] std::string property_date(i64 nanoseconds) {
            if (nanoseconds <= 0) {
                return "Unknown";
            }
            constexpr std::array<std::string_view, 12> MONTHS = {
                "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
            };
            const std::chrono::sys_time<std::chrono::nanoseconds> time{std::chrono::nanoseconds(nanoseconds)};
            const auto day = std::chrono::floor<std::chrono::days>(time);
            const std::chrono::year_month_day date(day);
            const std::chrono::hh_mm_ss clock(time - day);
            return std::format(
              "{} {} {}, {:02}:{:02} UTC",
              static_cast<unsigned>(date.day()),
              MONTHS[static_cast<unsigned>(date.month()) - 1],
              static_cast<int>(date.year()),
              clock.hours().count(),
              clock.minutes().count()
            );
        }

        [[nodiscard]] core::json::value property_value(
          core::json::value settings,
          core::json::value defaults,
          std::string_view key
        ) {
            return settings[key].is_valid() ? settings[key] : defaults[key];
        }

        [[nodiscard]] std::string property_text(
          core::json::value field,
          core::json::value value,
          const property_facts &facts
        ) {
            for (const auto choice : field["choices"]) {
                if (choice["value"] != value && !(value.is_null() && choice["value"].is_null())) {
                    continue;
                }
                std::string text(choice["title"].as_string());
                const auto storage = property_fact(facts, "storage");
                if (text == "Automatic" && !storage.empty()) {
                    const bool music = storage == "streamed";
                    if (field["key"].as_string() == "kind") {
                        text += music ? " (music)" : " (sound)";
                    } else if (field["key"].as_string() == "storage") {
                        text += music ? " (streamed)" : " (in memory)";
                    }
                }
                return text;
            }
            if (value.is_bool()) {
                return value.as_bool() ? "on" : "off";
            }
            if (value.is_string()) {
                return std::string(value.as_string());
            }
            if (value.is_number()) {
                const auto unit = field["unit"].as_string();
                return std::format("{}{}{}", value.as_f64(), unit.empty() ? "" : " ", unit);
            }
            return "—";
        }

        [[nodiscard]] bool property_enabled(
          core::json::value condition,
          core::json::value settings,
          core::json::value defaults,
          const property_facts &facts
        ) {
            if (!condition.is_object()) {
                return true;
            }
            const auto other = property_value(settings, defaults, condition["key"].as_string());
            const bool automatic = condition["automatic"].is_valid() && other == condition["automatic"];
            const auto actual = property_fact(facts, condition["fact"].as_string());
            if (automatic && actual.empty()) {
                // No successful import yet. A person must still be able to repair the settings.
                return true;
            }
            for (const auto match : condition["values"]) {
                if (automatic ? actual == match.as_string() : other == match) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string property_name(editor_context &context, assets::asset_id id) {
            const auto *database = context.asset_database();
            const auto file = database != nullptr ? database->find(id) : std::nullopt;
            if (!file) {
                return id.to_string();
            }
            return file->relativePath.substr(file->relativePath.rfind('/') + 1);
        }

        // A deleted source retains its pending edits for restoration, but cannot act on them while away.
        [[nodiscard]] bool property_source_available(editor_context &context, assets::asset_id source) {
            const auto *database = context.asset_database();
            const auto status = database != nullptr ? database->status_of(source) : std::nullopt;
            return status.has_value() && *status != assets::asset_record_status::MISSING_SOURCE;
        }

        [[nodiscard]] bool property_editable(const assets::asset_database &database, const assets::asset_record &file) {
            return !file.is_sub_asset() && !database.mounts()[file.mountIndex].readOnly &&
              (file.status == assets::asset_record_status::OK ||
               file.status == assets::asset_record_status::IMPORT_FAILED);
        }

        [[nodiscard]] std::optional<core::json::document> property_choice(
          std::string_view key,
          core::json::value field,
          core::json::value current,
          const property_facts &facts,
          kit::rect slot
        ) {
            const auto choices = field["choices"];
            usize selected = choices.size();
            std::vector<std::string> titles = {};
            titles.reserve(choices.size());
            for (const auto choice : choices) {
                const auto value = choice["value"];
                if (value == current || (value.is_null() && current.is_null())) {
                    selected = titles.size();
                }
                titles.push_back(property_text(field, value, facts));
            }
            const std::vector<std::string_view> names(titles.begin(), titles.end());
            const std::string fallback = property_text(field, current, facts);
            const kit::enum_field_props props = {.names = names, .placeholder = fallback};
            if (kit::enum_field(key, selected, props, slot).committed && selected < choices.size()) {
                return core::json::document::from_value(choices[selected]["value"]);
            }
            return std::nullopt;
        }

        struct property_number {
            std::string editing = {};
            core::json::document held = {};

            template<class T>
            [[nodiscard]] std::optional<core::json::document> draw(
              std::string_view key,
              T number,
              const kit::number_field_props &props,
              kit::rect slot
            ) {
                const auto result = kit::number_field("number", number, props, slot);
                // The kit also accepts inf and nan. Neither is a JSON number nor a request to use the default.
                if (!std::isfinite(static_cast<f64>(number))) {
                    editing.clear();
                    return std::nullopt;
                }
                if (result.committed || result.cancelled) {
                    editing.clear();
                    if (result.committed) {
                        return core::json::init_value(number).to_document();
                    }
                } else if (result.started || result.changed) {
                    editing = key;
                    held = core::json::init_value(number).to_document();
                }
                return std::nullopt;
            }
        };

        [[nodiscard]] std::optional<core::json::document> property_control(
          core::json::value field,
          core::json::value value,
          const property_facts &facts,
          property_number &number,
          kit::rect slot
        ) {
            const std::string key = std::format("{}_value", field["key"].as_string());
            if (field["choices"].size() != 0) {
                return property_choice(key, field, value, facts, slot);
            }
            const auto kind = field["kind"].as_string();
            if (kind == "switch") {
                const kit::checkbox_props props = {.checked = value.as_bool(), .name = field["label"].as_string()};
                if (kit::checkbox(key, props, slot)) {
                    return core::json::init_value(!props.checked).to_document();
                }
                return std::nullopt;
            }
            kit::number_field_props props = {};
            props.speed = field["step"].as_f64(props.speed);
            props.minimum = field["min"].as_f64(props.minimum);
            props.maximum = field["max"].as_f64(props.maximum);
            props.unit = field["unit"].as_string();
            const auto current = number.editing == key ? number.held.root() : value;
            if (kind == "integer") {
                return number.draw(key, current.as_i64(), props, slot);
            }
            return number.draw(key, current.as_f64(), props, slot);
        }

        void property_line(
          kit::property_section &section,
          std::string_view key,
          std::string_view label,
          std::string_view text,
          std::string_view hint = {}
        ) {
            const std::string full = hint.empty() ? std::string(text) : std::format("{}\n{}", text, hint);
            const kit::property_row row(section, key, {.label = label, .hint = hint, .valuesHint = full});
            kit::label({text, kit::type_role::MONO}, row.line(0));
            if (row.menu_requested()) {
                kit::open_popup("property_copy");
            }
            const kit::context_menu menu("property_copy", {.target = kit::context_target::NONE});
            if (menu.open() && kit::menu_item("copy_value", {.label = "Copy value"})) {
                kit::set_clipboard_text(text);
            }
        }

        void property_file(
          kit::property_grid &grid,
          const assets::asset_record &record,
          std::string_view path
        ) {
            kit::property_section section(grid, "source", {.title = "File"});
            if (!section.open()) {
                return;
            }
            const usize slash = path.rfind('/');
            const bool root = slash != std::string_view::npos && slash > 0 && path[slash - 1] == '/';
            const auto folder = path.substr(0, root ? slash + 1 : slash);
            property_line(section, "folder", "Folder", folder);
            property_line(section, "size", "Size", core::str::format_bytes(record.sourceSize), "The file on the disk");
            property_line(section, "changed", "Changed", property_date(record.sourceWriteTime),
              "When the file was last written");
            property_line(
              section,
              "uuid",
              "UUID",
              record.id.to_string(),
              "Scenes and prefabs name the file by this, so you can move or rename it. Right-click to copy."
            );
        }

        constexpr kit::widget_options PROPERTY_BLOCK = {
            .kind = kit::widget_kind::CONTAINER, .interactive = false, .hoverable = false, .focusable = false,
        };

        void property_users(
          kit::property_grid &grid,
          kit::rect body,
          const std::vector<resolving::user_file> *users
        ) {
            kit::property_section section(grid, "used_by", {.title = "Used By"});
            if (!section.open()) {
                return;
            }
            if (!users || users->empty()) {
                section.note(users ? "Not used by any scene or prefab" : "Searching...");
                return;
            }
            auto &kit = kit::require_kit();
            const auto height = kit.tokens().px(kit::metric::CONTROL_SMALL);
            const auto list = section.place({0.0f, height * static_cast<f32>(users->size())});
            const auto offset = std::max(0.0f, body.min.y - list.min.y);
            const auto first = static_cast<usize>(offset / height);
            for (usize index = first; index < users->size(); ++index) {
                const auto top = list.min.y + height * static_cast<f32>(index);
                if (top >= body.max.y) {
                    break;
                }
                const auto &file = (*users)[index];
                const auto path = std::string_view(file.path);
                const auto name = file.untitled ? path : path.substr(path.rfind('/') + 1);
                const kit::button_props props = {
                  .label = name,
                  .icon = look_of_asset(file.importer).icon,
                  .look = kit::button_look::GHOST,
                  .height = kit::control_height::SMALL,
                  .compact = true,
                };
                const auto width = std::min(list.width(), kit::measure(props, kit.metrics(), kit.tokens()).x);
                const kit::disabled_scope disabled(file.untitled || !path.starts_with("assets://"));
                if (kit::button(path, props, kit::rect::at({list.min.x, top}, {width, height}))) {
                    // The workspace routes links as assets/folder/file. Keep the hover in Assets' URI spelling.
                    kit.follow_link(std::format("assets/{}", path.substr(std::string_view("assets://").size())));
                }
                if (!file.untitled) {
                    (void) kit::tooltip(path);
                }
            }
        }

        void property_head(
          std::string_view name, std::string_view kind, asset_tile_look look, bool &locked, bool fileTab
        ) {
            auto &kit = kit::require_kit();
            // Private to the file head, like a module's own glyph. The general icon catalogue is unchanged.
            constexpr std::string_view LOCK = "asset_properties.lock";
            if (!kit.icons().contains(LOCK)) {
                constexpr std::string_view SVG =
                  R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.3" )"
                  R"(stroke-linejoin="round" stroke-linecap="round">)"
                  R"(<rect x="3.5" y="7.2" width="9" height="6.4" rx="1.2"/>)"
                  R"(<path d="M5.4 7.2V5a2.6 2.6 0 0 1 5.2 0v2.2"/></svg>)";
                const auto added = kit.icons().add(LOCK, SVG);
                CONJURE_ASSERT(added.has_value(), "the Properties lock must be a kit icon");
                (void) added;
            }
            const f32 scale = kit.tokens().scale;
            const f32 width = std::max(1.0f, kit::available_width());
            const kit::rect area = kit::rect::at(kit::layout_cursor(), math::vec2(width, 56.0f * scale));
            {
                kit::widget_scope block("asset_head", area, PROPERTY_BLOCK);
                block.paint().icon(look.icon, area.min + math::vec2(12.0f, 16.0f) * scale, 24.0f * scale, look.band);
            }
            const kit::layout_guard below;
            const f32 left = area.min.x + 48.0f * scale;
            const f32 right = std::max(left, area.max.x - (fileTab ? 8.0f : 44.0f) * scale);
            const auto slot = [&](f32 top, f32 height) {
                return kit::rect::at({left, area.min.y + top * scale}, {right - left, height * scale});
            };
            kit::label({name, kit::type_role::HEADING, kit::colour_token::STRONG}, slot(9.0f, 20.0f));
            (void) kit::tooltip(name);
            kit::label({kind, kit::type_role::CAPTION, kit::colour_token::MUTED}, slot(29.0f, 17.0f));
            if (fileTab) {
                return;
            }
            const kit::toggle_props toggle = {.icon = LOCK, .label = "Keep showing this file", .on = locked};
            const math::vec2 size = kit::measure(toggle, kit.metrics(), kit.tokens());
            const math::vec2 at(area.max.x - size.x - 8.0f * scale, area.centre().y - size.y * 0.5f);
            if (kit::toggle("keep_file", toggle, kit::rect::at(at, size))) {
                locked = !locked;
            }
            (void) kit::tooltip(toggle.label);
        }

        void property_picture(editor_context &context, asset_pictures &pictures, const assets::asset_record &record) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 width = std::max(1.0f, kit::available_width());
            const f32 side = std::min(width, 152.0f * tokens.scale);
            pictures.begin(context, asset_pictures::MAX_SIDE);
            const u64 texture = pictures.show(context, record.id, record.payloadHash);
            pictures.end(context);
            kit::widget_scope block("preview", math::vec2(width, side + 20.0f * tokens.scale),
              PROPERTY_BLOCK);
            const math::vec2 at(block.bounds().centre().x - side * 0.5f, block.bounds().min.y + 10.0f * tokens.scale);
            const auto area = kit::rect::at(at, math::vec2(side));
            block.paint().fill(block.bounds(), kit::colour_token::SUNKEN);
            block.paint().image(texture, area);
        }

        void property_notice(std::string_view text, kit::colour_token colour) {
            const auto &kit = kit::require_kit();
            const f32 width = std::max(1.0f, kit::available_width());
            const f32 pad = kit.tokens().px(kit::metric::PAD_CONTROL);
            const f32 room = std::max(1.0f, width - 2.0f * pad);
            const f32 gap = 4.0f * kit.tokens().scale;
            const f32 line = kit.metrics().measure(kit::type_role::BODY, "Ag").y;
            std::vector<std::string_view> lines = {};
            kit::detail::for_each_wrapped_line(text, room, kit.metrics(), kit::type_role::BODY,
              [&](std::string_view part) { lines.push_back(part); });
            const f32 height = static_cast<f32>(lines.size()) * line + 2.0f * gap;
            const auto area = kit::rect::at(kit::layout_cursor(), math::vec2(width, height));
            {
                kit::widget_scope block("notice", area, PROPERTY_BLOCK);
            }
            const kit::layout_guard below;
            f32 y = area.min.y + gap;
            for (const auto part : lines) {
                kit::label({part, kit::type_role::BODY, colour}, kit::rect::at({area.min.x + pad, y}, {room, line}));
                y += line;
            }
        }

        // A button across the panel, with the margin the notices around it have.
        [[nodiscard]] bool property_button(std::string_view key, std::string_view label) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 pad = tokens.px(kit::metric::PAD_CONTROL);
            const f32 gap = 4.0f * tokens.scale;
            const f32 height = 26.0f * tokens.scale;
            const f32 width = std::max(1.0f, kit::available_width());
            const auto area = kit::rect::at(kit::layout_cursor(), math::vec2(width, height + 2.0f * gap));
            {
                kit::widget_scope block("button_row", area, PROPERTY_BLOCK);
            }
            const kit::layout_guard below;
            const math::vec2 size(std::max(1.0f, width - 2.0f * pad), height);
            const kit::rect place = kit::rect::at(area.min + math::vec2(pad, gap), size);
            return kit::button(key, {.label = label, .fill = true}, place);
        }

        [[nodiscard]] bool property_problem(std::string_view reason, bool retained, bool retry = true) {
            const auto &kit = kit::require_kit();
            const f32 scale = kit.tokens().scale;
            const f32 pad = 10.0f * scale;
            const f32 width = std::max(1.0f, kit::available_width());
            const f32 room = std::max(1.0f, width - 4.0f * pad);
            std::vector<std::string_view> lines = {};
            const auto append = [&](std::string_view line) { lines.push_back(line); };
            kit::detail::for_each_wrapped_line(reason, room, kit.metrics(), kit::type_role::MONO, append);
            const usize problemLines = lines.size();
            if (retained) {
                kit::detail::for_each_wrapped_line(
                  "Your scenes keep the version that worked last.", room, kit.metrics(), kit::type_role::BODY, append
                );
            }
            const f32 line = kit.metrics().measure(kit::type_role::BODY, "Ag").y;
            const f32 height = (retry ? 86.0f : 54.0f) * scale + static_cast<f32>(lines.size()) * line;
            const auto area = kit::rect::at(kit::layout_cursor(), math::vec2(width, height));
            const math::vec2 origin = area.min + math::vec2(2.0f * pad, pad);
            {
                kit::widget_scope block("problem", area, PROPERTY_BLOCK);
                const kit::rect box{area.min + math::vec2(pad, 0.0f), area.max - math::vec2(pad)};
                block.paint().stroke(box, kit::colour_token::ERR, 5.0f * scale);
                block.paint().icon("asset.problem", origin, 16.0f * scale, kit::colour_token::ERR);
            }
            const kit::layout_guard below;
            const auto title = kit::rect::at(origin + math::vec2(22.0f * scale, 0.0f),
              math::vec2(std::max(1.0f, room - 22.0f * scale), 18.0f * scale));
            kit::label({"The last import failed", kit::type_role::HEADING, kit::colour_token::ERR}, title);
            f32 y = origin.y + 22.0f * scale;
            for (usize i = 0; i < lines.size(); ++i) {
                const auto colour = i < problemLines ? kit::colour_token::STRONG : kit::colour_token::MUTED;
                const auto role = i < problemLines ? kit::type_role::MONO : kit::type_role::BODY;
                kit::label({lines[i], role, colour}, kit::rect::at({origin.x, y}, {room, line}));
                (void) kit::tooltip(reason);
                y += line;
            }
            const auto button = kit::rect::at({origin.x, y + 6.0f * scale}, {room, 26.0f * scale});
            return retry && kit::button("reimport", {.label = "Reimport", .fill = true}, button);
        }
    }

    struct asset_properties_panel::state {
        resolving::usage_search users{};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        material_properties paint = {};
        sprite_sheet_window cutting{};
        assets::asset_id copied = {};
        assets::asset_id listedModel = {};
        assets::asset_id shownPart = {};
        u64 listedRevision = 0;
        std::vector<assets::asset_record> materials = {};

        void model_materials(
          kit::property_grid &grid,
          const assets::asset_database &database,
          assets::asset_id model
        ) {
            const auto revision = database.revision();
            if (model != listedModel || revision != listedRevision) {
                listedModel = model;
                listedRevision = revision;
                materials.clear();
                for (auto &part : database.records()) {
                    if (part.parentId == model &&
                      part.type == assets::asset_type_traits<renderer::material_asset>::id()) {
                        materials.push_back(std::move(part));
                    }
                }
                std::ranges::sort(materials, {}, &assets::asset_record::subPath);
            }
            if (materials.empty()) {
                return;
            }
            kit::property_section section(grid, "materials", {.title = "Materials"});
            if (section.open()) {
                for (const auto &part : materials) {
                    const auto &name = part.displayName.empty() ? part.subPath : part.displayName;
                    const kit::property_row row(section, part.subPath, {.label = name, .hint = part.subPath});
                    if (kit::button("part_" + part.id.to_string(), {.label = "View Material"}, row.line(0))) {
                        if (fileTab) {
                            shared->materialRequest = part.id;
                        } else {
                            shownPart = part.id;
                            id = part.id;
                        }
                    }
                }
            }
        }
#endif
        assets::asset_id id = {};
        bool locked = false;
        asset_pictures pictures{picture_user::PROPERTIES};
        assets::asset_id pictureSource = {};
        assets::asset_record requested = {};
        u64 requestedAttempt = 0;
        std::shared_ptr<property_read> read = {};
        std::optional<core::json::document> base = std::nullopt;
        core::json::document defaults = {};
        core::json::document fields = {};
        property_facts facts = {};
        f64 retryAt = 0.0;
        bool focused = false;
        bool fileTab = false;
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        std::unique_ptr<sound_tab> listening = {};
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        std::unique_ptr<picture_tab> canvas = {};
        std::unique_ptr<model_tab> geometry = {};
#endif
        property_number number = {};

        struct pending_source {
            std::string importer = {};
            std::string failure = {};
            u64 failedAttempt = 0;
        };

        // One edit history and one close question, even if both views are open at the same time.
        struct drafts {
            import_changes changes = {};
            assets::asset_id materialRequest = {};
            std::unordered_map<assets::asset_id, pending_source> sources = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            picture_uploads budget = {};
#endif
        };
        std::shared_ptr<drafts> shared;
        import_changes &changes = shared->changes;
        std::unordered_map<assets::asset_id, pending_source> &sources = shared->sources;

        explicit state(std::shared_ptr<drafts> edits = std::make_shared<drafts>()) :
            shared(std::move(edits)) {}

        struct prefab_notice {
            std::string reason = {};
            u64 attempt = 0;
        };
        std::unordered_map<assets::asset_id, prefab_notice> prefabNotices = {};
        assets::asset_id queued = {};
        bool reimport = false;
        bool announced = false;
        bool linear = false;

        [[nodiscard]] bool music() const {
            const auto chosen = base ? base->root()["kind"].as_string() : std::string_view{};
            return chosen == "music" || (chosen != "sound" && property_fact(facts, "storage") == "streamed");
        }

        void keep_picture(editor_context &context, assets::asset_id source) {
            if (source != pictureSource || source.is_null()) {
                pictures.clear(context);
                pictureSource = source;
            }
        }

        [[nodiscard]] std::vector<assets::asset_id> pending_files(editor_context &context) const {
            auto files = changes.pending();
            std::erase_if(files, [&context](const auto &source) {
                return !property_source_available(context, source);
            });
            return files;
        }

        [[nodiscard]] std::vector<assets::asset_id> reconciled_files(editor_context &context) {
            for (const auto &source : pending_files(context)) {
                reconcile(context, source);
            }
            return pending_files(context);
        }

        void forget(assets::asset_id source) {
            changes.revert(source);
            sources.erase(source);
            if (source == id) {
                number.editing.clear();
            }
        }

        void reconcile(
          assets::asset_id source,
          std::string_view importer,
          const core::json::document &settings,
          const core::json::document &fallbacks
        ) {
            const auto pending = sources.find(source);
            if (pending == sources.end() || pending->second.importer != importer) {
                return;
            }
            changes.rebase(source, settings, fallbacks);
            if (changes.options(source).root().size() == 0) {
                forget(source);
            }
        }

        // Also reconcile files hidden behind other tabs before asking to close or applying. Only a user action
        // reads their small sidecars here. No per-frame scan of pending files and no cooked data on this thread.
        void reconcile(editor_context &context, assets::asset_id source) {
            const auto *database = context.asset_database();
            if (database == nullptr || !sources.contains(source)) {
                return;
            }
            const auto meta = database->read_meta(source);
            if (meta.has_value() && meta.value().id == source) {
                const auto *importer = database->importers().find(meta.value().importerId);
                if (importer != nullptr) {
                    reconcile(source, meta.value().importerId, meta.value().settings, importer->default_settings());
                }
            }
        }

        [[nodiscard]] bool apply(editor_context &context, assets::asset_id source) {
            reconcile(context, source);
            const auto pending = sources.find(source);
            if (pending == sources.end()) {
                return true;
            }
            const auto *database = context.asset_database();
            const auto path = database != nullptr ? database->asset_path_of(source) : std::nullopt;
            if (!path) {
                pending->second.failure = "The source file is no longer in the project.";
                return false;
            }
            const auto outcome = support::run_command(context, "asset.import", core::json::object({
              {"source", *path}, {"expectedUuid", source.to_string()}, {"expectedImporter", pending->second.importer},
              {"options", changes.options(source)}
            }));
            if (!outcome.has_value()) {
                // Rolling back the sidecar can import the old settings successfully and clear last_import().
                pending->second.failure = outcome.get_error().message();
                pending->second.failedAttempt = database->last_import(source).attempt;
                return false;
            }
            const auto problem = outcome->root()["prefabProblem"].as_string();
            if (problem.empty()) {
                prefabNotices.erase(source);
            } else {
                prefabNotices[source] = {std::string(problem), database->last_import(source).attempt};
            }
            forget(source);
            if (requested.id == source) {
                requested = {};
            }
            return true;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The new cut goes out in one import with everything else that waits for the picture. When that fails, the
        // rest waits as before. Returns what the window has to say then.
        [[nodiscard]] std::string apply_cut(
          editor_context &context,
          assets::asset_id source,
          const core::json::document &cut
        ) {
            const auto *database = context.asset_database();
            const auto meta = database->read_meta(source);
            const auto *importer = meta.has_value() ? database->importers().find(meta.value().importerId) : nullptr;
            if (importer == nullptr) {
                return "The picture's import settings can't be read.";
            }
            const auto waiting = changes;
            const auto waitingSources = sources;
            const auto &settings = meta.value().settings;
            const auto fallbacks = importer->default_settings();
            reconcile(source, meta.value().importerId, settings, fallbacks);
            changes.edit(source, "spriteSheet", cut, settings, fallbacks);
            if (changes.options(source).root().size() == 0) {
                forget(source);
                return {};
            }
            sources[source].importer = meta.value().importerId;
            if (apply(context, source)) {
                return {};
            }
            std::string problem = std::move(sources[source].failure);
            changes = waiting;
            sources = waitingSources;
            return problem;
        }
#endif

        void refresh(
          editor_context &context,
          const assets::asset_database &database,
          const assets::asset_record &file,
          u64 attempt
        ) {
            const auto *importer = database.importers().find(file.importerId);
            if (requested.id != id || requestedAttempt != attempt || requested.settingsHash != file.settingsHash ||
              requested.payloadHash != file.payloadHash || requested.importerId != file.importerId ||
              requested.relativePath != file.relativePath || requested.importerVersion != file.importerVersion) {
                requested = file;
                requestedAttempt = attempt;
                number.editing.clear();
                read.reset();
                retryAt = 0.0;
                base.reset();
                facts.clear();
                fields = core::json::document::array();
                if (importer != nullptr) {
                    fields = describe_import_settings(*importer);
                    defaults = importer->default_settings();
                    auto labels = importer->describe_cooked(nullptr, 0, 0);
                    if (labels.has_value()) {
                        facts = std::move(labels).value();
                    }
                }
            }
            if (read && read->ready.load(std::memory_order_acquire)) {
                if (read->settings) {
                    base = std::move(read->settings);
                    reconcile(id, file.importerId, *base, defaults);
                }
                if (read->facts) {
                    facts = std::move(*read->facts);
                }
                read.reset();
                retryAt = core::default_clock().now_seconds() + 1.0;
            }
            const bool needSettings = fields.root().size() != 0 && !base;
            const bool needFacts = !facts.empty() && facts.front().text.empty() && file.payloadHash != 0;
            if ((!needSettings && !needFacts) || read || importer == nullptr ||
              core::default_clock().now_seconds() < retryAt) {
                return;
            }
            auto *jobs = context.engine_context().jobs;
            const auto path = database.file_path_of(id);
            const auto *cache = database.cache();
            const auto place = cache != nullptr ? cooked_place_of(*cache) : std::nullopt;
            if (jobs == nullptr || !path || !place) {
                return;
            }
            const auto *source = dynamic_cast<const core::vfs::native_file_system *>(
              database.mounts()[file.mountIndex].fileSystem
            );
            const auto root = source != nullptr ? std::optional(source->root()) : std::nullopt;
            read = std::make_shared<property_read>();
            const auto reader = database.importers().fact_reader(file.importerId);
            // Use a fresh, read-only file system. No database, registry or editor pointer escapes the frame.
            auto task = [answer = read, place = *place, file, path = *path, root, reader, needSettings, needFacts] {
                if (!core::jobs::is_main_thread()) {
                    if (needSettings && root) {
                        core::vfs::native_file_system files(*root, true);
                        auto meta = assets::read_asset_meta(files, assets::meta_path_of(path));
                        if (meta.has_value() && meta.value().id == file.id &&
                          meta.value().importerId == file.importerId &&
                          (file.status == assets::asset_record_status::IMPORT_FAILED ||
                           assets::canonical_settings_hash(meta.value().settings.root()) == file.settingsHash)) {
                            answer->settings = std::move(meta.value().settings);
                        }
                    }
                    if (needFacts) {
                        core::vfs::native_file_system files(place.root, true);
                        const assets::asset_cache cooked(files, place.cacheRoot, place.platform);
                        auto rows = read_import_facts(cooked, reader, file.id, file.payloadHash);
                        if (rows.has_value()) {
                            answer->facts = std::move(rows).value();
                        }
                    }
                }
                answer->ready.store(true, std::memory_order_release);
            };
            (void) jobs->schedule(std::move(task), core::jobs::job_priority::LOW);
        }

        void clear_queue() {
            queued = {};
            linear = false;
            reimport = false;
            announced = false;
        }

        void queue(bool retry) {
            queued = id;
            reimport = retry;
            announced = false;
        }

        [[nodiscard]] f32 bar(editor_context &context, kit::rect body) {
            const usize count = changes.options(id).root().size();
            const auto source = queued.is_null() ? id : queued;
            if ((count == 0 && queued.is_null()) || body.width() <= 0.0f || body.height() <= 0.0f ||
              !property_source_available(context, source)) {
                clear_queue();
                return 0.0f;
            }
            const kit::layout_guard keepCursor;
            const auto &tokens = kit::require_kit().tokens();
            const f32 scale = tokens.scale;
            const f32 height = std::min(body.height(), 41.0f * scale);
            const f32 pad = std::min(body.width() * 0.05f, 10.0f * scale);
            const f32 gap = std::min(body.width() * 0.04f, 6.0f * scale);
            const f32 room = body.width() - 2.0f * pad;
            const f32 button = std::min((room - gap) * 0.5f, 64.0f * scale);
            const f32 top = body.max.y - height;
            const f32 line = tokens.px(kit::metric::LINE_WIDTH);
            {
                const auto rule = kit::rect::at({body.min.x, top}, {body.width(), line});
                const auto area = kit::rect::at({body.min.x, top}, {body.width(), height});
                kit::widget_scope block("bar_line", area, PROPERTY_BLOCK);
                constexpr auto FILL = kit::colour_token::HEAD;
                constexpr auto LINE = kit::colour_token::LINE2;
                block.paint().fill(area, FILL);
                block.paint().fill(rule, LINE);
                block.describe(FILL, LINE, kit::colour_token::CLEAR, kit::type_role::BODY);
            }
            const auto place = [&](f32 x, f32 width) {
                const f32 high = std::min(height, 26.0f * scale);
                return kit::rect::at({x, top + (height - high) * 0.5f}, {width, high});
            };
            const f32 right = body.max.x - pad;
            const f32 left = body.min.x + pad;
            if (!queued.is_null()) {
                const auto progress = std::format("Importing {}...", property_name(context, queued));
                kit::label({progress, kit::type_role::BODY, kit::colour_token::STRONG}, place(left, room));
                (void) kit::tooltip(progress);
                announced = true;
                return height;
            }
            const auto text = std::format("{} change{}", count, count == 1 ? "" : "s");
            const auto space = std::max(0.0f, room - 2.0f * (button + gap));
            if (space > 0.0f) {
                kit::label({text, kit::type_role::BODY, kit::colour_token::BODY_TEXT}, place(left, space));
            }
            const auto revertPlace = place(right - 2.0f * button - gap, button);
            if (kit::button("revert_import", {.label = "Revert", .fill = true}, revertPlace)) {
                forget(id);
            }
            const kit::button_props applyButton = {.label = "Apply", .look = kit::button_look::PRIMARY, .fill = true};
            if (kit::button("apply_import", applyButton, place(right - button, button))) {
                queue(false);
            }
            return height;
        }

        void settings(
          kit::property_grid &grid,
          editor_context &context,
          asset_properties_panel &panel,
          bool editable
        ) {
            if (fields.root().size() == 0) {
                return;
            }
            kit::property_section section(grid, "settings", {.title = "Import settings"});
            if (!section.open()) {
                number.editing.clear();
                return;
            }
            const kit::id_scope source(id.to_string());
            const auto patch = changes.options(id);
            auto values = base.value_or(core::json::document::object());
            (void) values.merge_patch(patch);
            // An explicit storage choice tells us nothing about what Automatic would have picked.
            const property_facts unknown = {};
            const bool thresholdChanged = patch.root().contains("streamThresholdSeconds");
            const bool fromAuto = base &&
              property_value(base->root(), defaults.root(), "storage").as_string() == "auto";
            const auto &automatic = fromAuto && !thresholdChanged ? facts : unknown;
            const auto &kindFacts = !patch.root().contains("storage") && !thresholdChanged ? facts : unknown;
            for (const auto field : fields.root()) {
                // A sheet is an object with a window of its own. Never send it through the generic numeric editor.
                const bool sheet = field["kind"].as_string() == "spriteSheet";
                const auto key = field["key"].as_string();
                const auto label = field["label"].as_string();
                const auto value = property_value(values.root(), defaults.root(), key);
                const bool changed = patch.root()[key].is_valid();
                const auto condition = field["onlyWhile"];
                const auto &choices = key == "kind" ? kindFacts : key == "storage" ? automatic : facts;
                const auto &actual = condition["fact"].as_string() == "storage" ? automatic : facts;
                const bool enabled = property_enabled(condition, values.root(), defaults.root(), actual);
                std::string hint(field["tooltip"].as_string());
                if (!enabled && !condition["text"].as_string().empty()) {
                    hint += std::format("\n{}", condition["text"].as_string());
                }
                if (changed && sheet) {
                    hint += "\nNot applied yet.";
                } else if (changed && base) {
                    const auto original = property_value(base->root(), defaults.root(), key);
                    hint += std::format("\nNot applied yet. It was {}.", property_text(field, original, choices));
                }
                // All import row marks come from here. The accent dot denotes an unapplied edit, independent
                // of whether the displayed value differs from the importer's default.
                const kit::property_row_props props = {.label = label, .hint = hint, .marks = {}};
                std::optional<kit::disabled_scope> disabled(std::in_place, !enabled || !editable);
                const kit::property_row row(section, key, props);
                if (!base) {
                    kit::label({.text = "…"}, row.line(0));
                    continue;
                }
                if (changed) {
                    kit::dot({.colour = kit::colour_token::ACCENT}, row.slots().status);
                    (void) kit::tooltip(hint);
                }
                if (sheet) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                    if (kit::button("cut_sheet", {.label = "Cut Sprite Sheet..."}, row.line(0))) {
                        cutting.open(context, id, patch);
                    }
#endif
                } else if (auto edited = property_control(field, value, choices, number, row.line(0))) {
                    (void) panel.stage(context, key, *edited);
                }
                disabled.reset();
                if (row.menu_requested()) {
                    kit::open_popup("setting_menu");
                }
                const kit::context_menu menu("setting_menu", {.target = kit::context_target::NONE});
                if (menu.open()) {
                    if (kit::menu_item("copy", {.label = "Copy setting name"})) {
                        kit::set_clipboard_text(key);
                    }
                    // Null takes the setting out of the sidecar. A Collision that is left out means none.
                    const auto fallback = default_import_value(requested.importerId, key);
                    const bool named = !fallback.root().is_null();
                    const bool canReset = editable && (named ? enabled && value != fallback.root() :
                      base->root().contains(key) || changed);
                    const std::string text = named ?
                      std::format("Use default ({})", property_text(field, fallback.root(), choices)) : "Use default";
                    if (kit::menu_item("default", {.label = text, .enabled = canReset})) {
                        (void) panel.stage(context, key, fallback);
                    }
                }
            }
        }
    };

    asset_properties_panel::asset_properties_panel() :
        editor_panel("Properties"),
        mState(std::make_unique<state>()) {}

    asset_properties_panel::asset_properties_panel(
      asset_properties_panel &properties, assets::asset_id source, preview_kind kind
    ) :
        editor_panel(kind == preview_kind::MODEL ? "Model" : kind == preview_kind::SOUND ? "Sound" : "Picture"),
        mState(std::make_unique<state>(properties.mState->shared)) {
        mState->fileTab = true;
        mState->id = source;
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (kind == preview_kind::SOUND) {
            mState->listening = std::make_unique<sound_tab>();
            return;
        }
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (kind == preview_kind::MODEL) {
            mState->geometry = std::make_unique<model_tab>();
            return;
        }
        mState->canvas = std::make_unique<picture_tab>();
#endif
    }

    asset_properties_panel::~asset_properties_panel() = default;

    std::string_view asset_properties_panel::icon() const noexcept {
        if (!mState->fileTab) {
            return editor_panel::icon();
        }
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (mState->listening) {
            return mState->music() ? MUSIC_TILE_ICON : SOUND_TILE_ICON;
        }
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (mState->geometry) {
            return "tile.model";
        }
#endif
        return mState->requested.importerId == "conjure.renderer.environment" ? "tile.environment" : TEXTURE_TILE_ICON;
    }

    assets::asset_id asset_properties_panel::take_material_request() {
        return std::exchange(mState->shared->materialRequest, assets::asset_id{});
    }

    bool asset_properties_panel::fit_picture() {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (mState->geometry && focused()) {
            mState->geometry->fit();
            return true;
        }
        if (mState->canvas && focused()) {
            mState->canvas->fit();
            return true;
        }
#endif
        return false;
    }

    void asset_properties_panel::show(const assets::asset_id &id, bool explicitOpen) {
        if (!mState->fileTab && !id.is_null() && id != shown() &&
          (explicitOpen || (is_open() && !mState->locked))) {
            mState->users.cancel();
            mState->id = id;
        }
    }

    assets::asset_id asset_properties_panel::shown() const noexcept {
        return mState->id;
    }

    bool asset_properties_panel::locked() const noexcept {
        return mState->locked;
    }

    bool asset_properties_panel::stage(
      editor_context &context,
      std::string_view key,
      const core::json::document &value
    ) {
        auto &data = *mState;
        const auto *database = context.asset_database();
        const auto file = database != nullptr ? database->find(shown()) : std::nullopt;
        if (!file || !property_editable(*database, *file) || !data.queued.is_null()) {
            return false;
        }
        const auto *importer = database->importers().find(file->importerId);
        const auto pending = data.sources.find(shown());
        if (importer == nullptr || (pending != data.sources.end() && pending->second.importer != file->importerId)) {
            return false;
        }
        const auto descriptions = importer->describe_settings();
        bool known = false;
        for (const auto field : descriptions.root()) {
            if (field["key"].as_string() == key) {
                known = true;
                break;
            }
        }
        if (!known) {
            return false;
        }
        const auto meta = database->read_meta(shown());
        if (!meta.has_value() || meta.value().id != shown() || meta.value().importerId != file->importerId) {
            return false;
        }
        const auto defaults = importer->default_settings();
        if (data.requested.id == shown() && data.requested.importerId == file->importerId) {
            // The watcher may still be behind this sidecar. An older read cannot rebase the new edit.
            if (data.read && !data.base) {
                data.read.reset();
                data.retryAt = 0.0;
            }
            data.base = meta.value().settings;
        }
        data.reconcile(shown(), file->importerId, meta.value().settings, defaults);
        data.changes.edit(shown(), key, value, meta.value().settings, defaults);
        if (data.changes.options(shown()).root().size() == 0) {
            data.forget(shown());
        } else {
            data.sources[shown()].importer = file->importerId;
        }
        return true;
    }

    std::string asset_properties_panel::close_question(editor_context &context) {
        const auto files = mState->reconciled_files(context);
        if (files.empty()) {
            return {};
        }
        std::string who = property_name(context, files.front());
        if (files.size() > 1) {
            who += std::format(" and {} more file{}", files.size() - 1, files.size() == 2 ? "" : "s");
        }
        return std::format("Import settings of {} are not applied", who);
    }

    std::string asset_properties_panel::waiting_files(editor_context &context) {
        const auto *database = context.asset_database();
        if (database == nullptr) {
            return {};
        }
        std::string names = {};
        for (const auto &id : mState->reconciled_files(context)) {
            if (!names.empty()) {
                names += ", ";
            }
            const auto path = database->asset_path_of(id);
            names += path ? *path : property_name(context, id);
        }
        return names;
    }

    std::string asset_properties_panel::apply_progress(editor_context &context) const {
        std::string names = {};
        for (const auto &id : mState->pending_files(context)) {
            if (!names.empty()) {
                names += ", ";
            }
            names += property_name(context, id);
        }
        return names.empty() ? std::string{} : std::format("Importing {}...", names);
    }

    bool asset_properties_panel::apply_all(editor_context &context) {
        mState->clear_queue();
        for (const auto &id : mState->pending_files(context)) {
            if (!mState->apply(context, id)) {
                show(id, true);
                return false;
            }
        }
        return true;
    }

    void asset_properties_panel::discard_all() {
        mState->changes.clear();
        mState->sources.clear();
        mState->clear_queue();
        mState->number.editing.clear();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mState->cutting.discard();
#endif
    }

    bool asset_properties_panel::undo_focused(editor_context &context) {
        return undo_focused(context, focused());
    }

    bool asset_properties_panel::focused() const noexcept {
        return is_open() && mState->focused;
    }

    bool asset_properties_panel::can_undo_waiting(editor_context &context) const {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (is_open() && mState->paint.active(shown())) {
            return true;
        }
#endif
        return is_open() && mState->sources.contains(shown()) && property_source_available(context, shown());
    }

    bool asset_properties_panel::undo_focused(editor_context &context, bool hadFocus) {
        if (!hadFocus || !can_undo_waiting(context)) {
            return false;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (mState->paint.active(shown())) {
            mState->paint.cancel(context);
            return true;
        }
#endif
        if (!mState->queued.is_null()) {
            return true;
        }
        mState->reconcile(context, shown());
        if (!mState->changes.undo(shown())) {
            return false;
        }
        if (mState->changes.options(shown()).root().size() == 0) {
            mState->forget(shown());
        }
        return true;
    }

    bool asset_properties_panel::dragging_model() const {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return is_open() && mState->geometry && mState->geometry->dragging();
#else
        return false;
#endif
    }

    bool asset_properties_panel::submit_model(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return is_open() && mState->geometry && mState->geometry->submit(context);
#else
        (void) context;
        return false;
#endif
    }

    void asset_properties_panel::update(editor_context &context) {
        auto &data = *mState;
        if (!is_open()) {
            data.users.cancel();
        }
        if (data.fileTab && is_open() && !property_source_available(context, shown())) {
            set_open(false);
        }
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (data.listening) {
            data.listening->update(context, is_open() ? shown() : assets::asset_id{});
        }
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (data.geometry) {
            data.geometry->update(context, is_open() ? shown() : assets::asset_id{});
        }
        if (data.canvas && !is_open()) {
            data.canvas->clear(context);
        }
#endif
        if (data.fileTab && context.viewed_prefab()) {
            // Release closed views, but never apply a pending import in the prefab preview.
            if (!is_open()) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                data.cutting.discard();
#endif
                data.keep_picture(context, {});
            }
            return;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        data.paint.update(context, is_open() ? shown() : assets::asset_id{});
        if (!is_open()) {
            data.cutting.discard();
        }
        data.cutting.update(context, [&](const assets::asset_id &source, const core::json::document &cut) {
            return data.apply_cut(context, source, cut);
        });
#endif
        data.keep_picture(context, is_open() ? shown() : assets::asset_id{});
        if (!is_open() && !data.announced) {
            data.clear_queue();
            data.focused = false;
        }
        const auto source = data.queued;
        if (source.is_null()) {
            return;
        }
        // Undo can restore a deleted file between update and draw. Cancel even before progress is shown.
        if (!property_source_available(context, source)) {
            data.clear_queue();
            return;
        }
        if (!data.announced) {
            return;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (data.linear) {
            data.clear_queue();
            data.paint.fix(context, data.changes, source);
            return;
        }
#endif
        const bool retry = data.reimport;
        data.clear_queue();
        if (retry) {
            const auto result = support::run_status(context, "asset.reimport",
              core::json::object({{"asset", source.to_string()}}));
            if (auto pending = data.sources.find(source); result.has_value() && pending != data.sources.end()) {
                pending->second.failure.clear();
            }
        } else if (!data.apply(context, source)) {
            show(source, true);
        }
    }

    void asset_properties_panel::skip_contents(editor_context &context, const kit::panel_shell &) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mState->paint.cancel(context);
        if (mState->canvas) {
            mState->canvas->clear(context);
        }
#else
        (void) context;
#endif
        mState->focused = false;
        mState->number.editing.clear();
        if (!mState->announced) {
            mState->clear_queue();
        }
    }

    void asset_properties_panel::decorate(editor_context &, kit::panel_shell &shell) {
        shell.set_flush(true);
        if (mState->fileTab) {
            shell.set_scrollable(false);
            // The colour the file's kind has on its tile and in the head beside the canvas.
            const auto shown = icon();
            shell.set_icon(
              shown, shown == "tile.model" ? kit::colour_token::BAND_MODEL :
              shown == "tile.environment" ? kit::colour_token::BAND_ENVIRONMENT :
              shown == TEXTURE_TILE_ICON ? kit::colour_token::BAND_TEXTURE : kit::colour_token::BAND_SOUND
            );
        }
    }

    void asset_properties_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        const kit::stock_canary_scope canary;
        state &data = *mState;
        data.focused = kit::window_focused();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!context.viewed_prefab()) {
            data.cutting.draw(context);
        }
#endif
        const auto *database = context.asset_database();
        const auto file = database != nullptr ? database->find(shown()) : std::nullopt;
        kit::rect body = shell.body();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (file && context.viewed_prefab() && data.focused && !kit::text_input_active() &&
          !kit::any_popup_open() && kit::key_pressed(platform::key::F, true)) {
            (void) fit_picture();
        }
        if (data.geometry && file) {
            const auto attempt = database->last_import(file->id).attempt;
            // Only the applied mode counts. A previous import may have left a
            // collision part behind for references in an existing scene.
            const auto collision = data.base && data.requestedAttempt == attempt ?
              data.base->root()["collision"].as_string() : std::string_view{};
            body = data.geometry->draw(context, body, *file, attempt, collision);
        }
        if (data.canvas && file) {
            const auto attempt = database->last_import(file->id).attempt;
            body = data.canvas->draw(context, body, *file, attempt, data.shared->budget);
        }
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (data.listening && file) {
            body = data.listening->draw(context, body, *file, database->last_import(file->id).attempt);
        }
#endif
        if (data.fileTab && file) {
            if (body.empty()) {
                return;
            }
            auto layout = kit::save_layout_state();
            layout.cursor = body.min;
            kit::restore_layout_state(layout);
        }
        if (context.viewed_prefab()) {
            (void) kit::empty_state("prefab_locked", {.text = prefab_panel_notice(context)}, body);
            return;
        }
        const f32 reserve = data.bar(context, body);
        if (!shell.begin_content(reserve)) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            data.paint.cancel(context);
#endif
            return;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const bool part = file && file->is_sub_asset() &&
          file->type == assets::asset_type_traits<renderer::material_asset>::id();
        const bool material = part || (file && file->importerId == renderer::MATERIAL_IMPORTER_ID);
        if (data.copied != shown()) {
            data.copied = {};
        }
        if (!material) {
            data.paint.update(context, {});
        }
#endif
        if (!file) {
            data.users.cancel();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (!data.shownPart.is_null() && data.shownPart == shown() && database &&
              database->find(data.listedModel)) {
                property_notice("The model no longer has that material.", kit::colour_token::WARNING);
                if (property_button("back_to_model", "Back to Model")) {
                    show(data.listedModel, true);
                }
                return;
            }
#endif
            const auto missing = data.sources.find(shown());
            if (missing != data.sources.end() && !missing->second.failure.empty()) {
                (void) property_problem(missing->second.failure, false, false);
                return;
            }
            (void) kit::empty_state("choose_file", {.text = "Choose a file in Assets to see its properties"});
            return;
        }
        const auto messages = database->last_import(file->id);
        data.refresh(context, *database, *file, messages.attempt);
        const auto path = database->asset_path_of(file->id).value_or(file->relativePath);
        const auto name = file->is_sub_asset() && !file->displayName.empty() ?
          std::string_view(file->displayName) : std::string_view(path).substr(path.rfind('/') + 1);
        const auto *type = database->types().find(file->type);
        const auto registered = type != nullptr ? std::string_view(type->name) :
          asset_type_of_importer(file->importerId);
        asset_tile_look look = look_of_asset(registered);
        const bool sound = look.icon == SOUND_TILE_ICON;
        const std::string kind = sound ? "Sound" : registered.empty() ? "File" : display::asset_type_title(registered);
        if (sound && data.music()) {
            look.icon = MUSIC_TILE_ICON;
        }
        property_head(name, look.icon == MUSIC_TILE_ICON ? "Music" : kind, look, data.locked, data.fileTab);
        if (!data.fileTab && look.icon == TEXTURE_TILE_ICON && file->payloadHash != 0) {
            // A click in Assets can change the selection between update and this draw.
            data.keep_picture(context, file->id);
            property_picture(context, data.pictures, *file);
        }
        const auto pending = data.sources.find(file->id);
        std::string_view reason = messages.failure;
        if (pending != data.sources.end() && !pending->second.failure.empty()) {
            if (messages.attempt != pending->second.failedAttempt) {
                pending->second.failure.clear();
            } else if (reason.empty()) {
                reason = pending->second.failure;
            }
        }
        const bool failed = !reason.empty() || file->status == assets::asset_record_status::IMPORT_FAILED;
        if (reason.empty()) {
            reason = "Reimport the file to see why it failed.";
        }
        const bool retry = failed && property_problem(
          support::import_problem(context, reason), file->payloadHash != 0, !file->is_sub_asset()
        );
        if (retry && data.queued.is_null()) {
            data.queue(true);
        }
        if (database->is_import_deferred(file->id)) {
            property_notice("Waiting to import", kit::colour_token::MUTED);
        }
        if (const auto notice = data.prefabNotices.find(file->id); notice != data.prefabNotices.end()) {
            if (notice->second.attempt != messages.attempt) {
                data.prefabNotices.erase(notice);
            } else {
                property_notice(std::format("Prefab unchanged: {}", notice->second.reason), kit::colour_token::WARNING);
                property_notice("Create Prefab on the model in Assets, then drag the new prefab into the Scene.",
                  kit::colour_token::WARNING);
            }
        }
        for (const std::string &warning : messages.warnings) {
            property_notice(warning, kit::colour_token::WARNING);
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (part) {
            const kit::id_scope source(file->id.to_string());
            if (property_button("back_to_model", "Back to Model")) {
                show(file->parentId, true);
                return;
            }
            property_notice("This material comes from the model. Reimporting the model replaces it.",
              kit::colour_token::MUTED);
            const auto &mount = database->mounts()[file->mountIndex];
            const bool local = !mount.readOnly && mount.fileSystem == &database->vfs();
            const kit::disabled_scope disabled(!local || failed || !data.queued.is_null() ||
              database->is_import_deferred(file->parentId) || !data.paint.can_copy(*file));
            if (property_button("copy_material", "Make a Copy to Change")) {
                data.copied = data.paint.copy(context);
                if (!data.copied.is_null()) {
                    show(data.copied, true);
                    return;
                }
            }
        } else if (data.copied == file->id) {
            property_notice("Copy created. Drag it to a material slot in the Inspector to use it.",
              kit::colour_token::MUTED);
        }
#endif
        kit::property_grid grid("properties", {
          .pinColumn = false, .resizable = true, .persistScope = "asset_properties",
        });
        const bool compatible = pending == data.sources.end() || pending->second.importer == file->importerId;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!file->is_sub_asset() && file->importerId == renderer::GLTF_IMPORTER_ID) {
            data.model_materials(grid, *database, file->id);
            if (shown() != file->id) {
                return;
            }
        }
        if (material && context.project() != nullptr) {
            const bool editable = !failed && property_editable(*database, *file) && data.queued.is_null() &&
              !database->is_import_deferred(file->id);
            data.paint.draw(context, asset_fields(context), grid, *file, messages.attempt, data.changes, editable);
            if (const auto texture = data.paint.take_fix(); !texture.is_null()) {
                data.queued = texture;
                data.linear = true;
                data.announced = false;
            }
            if (!data.paint.problem().empty()) {
                property_notice(data.paint.problem(), kit::colour_token::WARNING);
            }
            if (part) {
                property_users(grid, body, data.users.poll(context, file->id));
                return;
            }
        }
#endif
        data.settings(grid, context, *this, compatible && property_editable(*database, *file) && data.queued.is_null());
        if (!data.facts.empty() && file->payloadHash != 0) {
            const kit::property_section_props props = {.title = kind, .tag = failed ? "last good import" : ""};
            kit::property_section section(grid, "facts", props);
            if (section.open()) {
                for (const auto &fact : data.facts) {
                    if (!fact.label.empty()) {
                        const auto help = import_fact_help(file->importerId, fact.key);
                        property_line(section, fact.key, fact.label, fact.text.empty() ? "…" : fact.text, help);
                    }
                }
            }
        }
        property_file(grid, *file, path);
        property_users(grid, body, data.users.poll(context, file->id));
    }
}
