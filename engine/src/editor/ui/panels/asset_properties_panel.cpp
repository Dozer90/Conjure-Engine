#include "conjure/editor/ui/panels/asset_properties_panel.h"

#include "editor/core/import_facts.h"
#include "editor/core/import_help.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/asset_pictures.h"
#include "editor/ui/cooked_files.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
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
                return value.as_bool() ? "On" : "Off";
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

        void property_head(std::string_view name, std::string_view kind, asset_tile_look look, bool &locked) {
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
            const f32 right = std::max(left, area.max.x - 44.0f * scale);
            const auto slot = [&](f32 top, f32 height) {
                return kit::rect::at({left, area.min.y + top * scale}, {right - left, height * scale});
            };
            kit::label({name, kit::type_role::HEADING, kit::colour_token::STRONG}, slot(9.0f, 20.0f));
            (void) kit::tooltip(name);
            kit::label({kind, kit::type_role::CAPTION, kit::colour_token::MUTED}, slot(29.0f, 17.0f));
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

        [[nodiscard]] bool property_problem(std::string_view reason, bool retained) {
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
            const f32 height = 86.0f * scale + static_cast<f32>(lines.size()) * line;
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
            return kit::button("reimport", {.label = "Reimport", .fill = true}, button);
        }
    }

    struct asset_properties_panel::state {
        assets::asset_id id = {};
        bool locked = false;
        asset_pictures pictures{true};
        assets::asset_record requested = {};
        std::shared_ptr<property_read> read = {};
        std::optional<core::json::document> base = std::nullopt;
        core::json::document defaults = {};
        core::json::document fields = {};
        property_facts facts = {};
        f64 retryAt = 0.0;

        void refresh(
          editor_context &context,
          const assets::asset_database &database,
          const assets::asset_record &file
        ) {
            const auto *importer = database.importers().find(file.importerId);
            if (requested.id != id || requested.settingsHash != file.settingsHash ||
              requested.payloadHash != file.payloadHash || requested.importerId != file.importerId ||
              requested.relativePath != file.relativePath || requested.importerVersion != file.importerVersion) {
                requested = file;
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
                          assets::canonical_settings_hash(meta.value().settings.root()) == file.settingsHash) {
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

        void settings(kit::property_grid &grid) const {
            if (fields.root().size() == 0) {
                return;
            }
            kit::property_section section(grid, "settings", {.title = "Import settings"});
            if (!section.open()) {
                return;
            }
            for (const auto field : fields.root()) {
                const auto key = field["key"].as_string();
                const auto label = field["label"].as_string();
                const auto hint = field["tooltip"].as_string();
                const kit::property_row row(section, key, {.label = label, .hint = hint});
                const auto value = base ? property_value(base->root(), defaults.root(), key) : core::json::value{};
                const std::string text = base ? property_text(field, value, facts) : "…";
                kit::label({.text = text}, row.line(0));
            }
        }
    };

    asset_properties_panel::asset_properties_panel() :
        editor_panel("Properties"),
        mState(std::make_unique<state>()) {}

    asset_properties_panel::~asset_properties_panel() = default;

    void asset_properties_panel::show(const assets::asset_id &id, bool explicitOpen) {
        if (!id.is_null() && (explicitOpen || (is_open() && !mState->locked))) {
            mState->id = id;
        }
    }

    assets::asset_id asset_properties_panel::shown() const noexcept {
        return mState->id;
    }

    bool asset_properties_panel::locked() const noexcept {
        return mState->locked;
    }

    void asset_properties_panel::decorate(editor_context &, kit::panel_shell &shell) {
        shell.set_flush(true);
    }

    void asset_properties_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        const kit::stock_canary_scope canary;
        if (!shell.begin_content()) {
            return;
        }
        const auto *database = context.asset_database();
        const auto file = database != nullptr ? database->find(shown()) : std::nullopt;
        if (!file) {
            (void) kit::empty_state("choose_file", {.text = "Choose a file in Assets to see its properties"});
            return;
        }
        state &data = *mState;
        data.refresh(context, *database, *file);
        const auto path = database->asset_path_of(file->id).value_or(file->relativePath);
        const auto name = std::string_view(path).substr(path.rfind('/') + 1);
        const auto *type = database->types().find(file->type);
        const auto registered = type != nullptr ? std::string_view(type->name) :
          asset_type_of_importer(file->importerId);
        asset_tile_look look = look_of_asset(registered);
        const bool sound = look.icon == SOUND_TILE_ICON;
        const std::string kind = sound ? "Sound" : registered.empty() ? "File" : display::asset_type_title(registered);
        if (sound) {
            const auto chosen = data.base ? data.base->root()["kind"].as_string() : std::string_view();
            if (chosen == "music" || (chosen != "sound" && property_fact(data.facts, "storage") == "streamed")) {
                look.icon = MUSIC_TILE_ICON;
            }
        }
        property_head(name, look.icon == MUSIC_TILE_ICON ? "Music" : kind, look, data.locked);
        if (look.icon == TEXTURE_TILE_ICON && file->payloadHash != 0) {
            property_picture(context, data.pictures, *file);
        }
        const auto messages = database->last_import(file->id);
        const bool failed = !messages.failure.empty() || file->status == assets::asset_record_status::IMPORT_FAILED;
        const std::string_view reason = messages.failure.empty() ?
          "Reimport the file to see why it failed." : std::string_view(messages.failure);
        if (failed && property_problem(reason, file->payloadHash != 0)) {
            support::fire_command(context, "asset.reimport", core::json::object({{"asset", file->id.to_string()}}));
        }
        if (database->is_import_deferred(file->id)) {
            support::hint_line("Waiting to import");
        }
        for (const std::string &warning : messages.warnings) {
            support::paragraph(warning, kit::type_role::BODY, kit::colour_token::WARNING);
        }
        kit::property_grid grid("properties", {
          .pinColumn = false, .resizable = true, .persistScope = "asset_properties",
        });
        data.settings(grid);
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
    }
}
