#include "editor/ui/panels/material_properties.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/core/commands/material_edit.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "editor/kit/colour_forms.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/cooked_files.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/panels/import_changes.h"
#include "editor/ui/ui_common.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace conjure::editor::ui {

    struct material_read {
        std::atomic<bool> ready = false;
        core::json::document fields = {};
        std::string source = {};
        std::string meta = {};
        std::string path = {};
        std::string problem = {};
        bool writable = false;
    };

    struct material_map {
        assets::asset_id id = {};
        u64 payload = 0;
        std::atomic<bool> ready = false;
        bool srgb = false;
    };

    namespace {
        constexpr std::array<std::string_view, 3> MODE_NAMES = {"Solid", "Cut Out", "See-Through"};
        constexpr std::array<std::string_view, 3> MODE_KEYS = {"opaque", "mask", "blend"};

        [[nodiscard]] core::json::document material_fields(const renderer::material_asset &asset) {
            auto fields = core::json::document::parse(asset.to_json());
            return fields.has_value() ? std::move(*fields) : core::json::document{};
        }

        // Only the job opens the files. A stale selection simply drops its share of the answer.
        void read_material(
          material_read &answer,
          const assets::asset_record &file,
          const std::filesystem::path &root,
          const std::string &path,
          const cooked_place &place
        ) {
            core::vfs::native_file_system files(root, true);
            if (file.status == assets::asset_record_status::OK && !file.is_sub_asset()) {
                auto bytes = files.read_file(path);
                auto sidecar = files.read_file(assets::meta_path_of(path));
                if (bytes.has_value() && sidecar.has_value()) {
                    const auto asset = renderer::material_asset::parse_blob(*bytes);
                    if (asset.has_value()) {
                        answer.fields = material_fields(*asset);
                        answer.source.assign(reinterpret_cast<const char *>(bytes->data()), bytes->size());
                        answer.meta.assign(reinterpret_cast<const char *>(sidecar->data()), sidecar->size());
                        if (is_read_only_file(files, path)) {
                            answer.problem = "This material is read-only.";
                        } else {
                            answer.writable = true;
                        }
                        return;
                    }
                }
                answer.problem = "The material or its sidecar cannot be read. Check the files and reimport.";
            }
            core::vfs::native_file_system storage(place.root, true);
            const assets::asset_cache cooked(storage, place.cacheRoot, place.platform);
            const auto blob = cooked.read(file.id);
            if (blob.has_value() && blob->header.id == file.id && blob->header.type == file.type &&
              blob->header.payloadHash == file.payloadHash) {
                const auto asset = renderer::material_asset::parse_blob(blob->payload);
                if (asset.has_value()) {
                    answer.fields = material_fields(*asset);
                } else {
                    answer.problem = "The saved material cannot be read. Reimport the source.";
                }
            } else if (file.is_sub_asset()) {
                answer.problem = "The model material is unavailable. Reimport the model.";
            }
        }

        [[nodiscard]] bool fits_material_row(
          std::string_view key,
          const core::json::value &current,
          const core::json::value &value
        ) {
            if (current.is_bool()) {
                return value.is_bool();
            }
            if (key == "alphaMode") {
                return std::ranges::find(MODE_KEYS, value.as_string()) != MODE_KEYS.end();
            }
            const auto finite = [](const core::json::value &number) {
                return std::isfinite(number.as_f32(std::numeric_limits<f32>::quiet_NaN()));
            };
            if (current.is_array()) {
                if (!value.is_array() || value.size() != current.size()) {
                    return false;
                }
                for (const auto channel : value) {
                    if (!finite(channel)) {
                        return false;
                    }
                }
                return true;
            }
            return finite(value);
        }

        [[nodiscard]] kit::edit_result material_control(
          std::string_view key,
          core::json::value current,
          core::json::document &answer,
          bool alpha,
          std::string_view form,
          kit::rect bounds
        ) {
            const auto name = std::format("{}_value", key);
            if (current.is_array()) {
                std::array<f32, 4> channels = {};
                for (usize i = 0; i < current.size(); ++i) {
                    channels[i] = current[i].as_f32();
                }
                const auto visible = alpha ? current.size() : usize{3};
                const kit::colour_field_props props = {.alpha = alpha, .hdr = key == "emissiveFactor"};
                const auto edit =
                  kit::detail::colour_row(name, std::span(channels).first(visible), props, bounds, form);
                if (edit.changed || edit.committed) {
                    answer = core::json::document::array();
                    for (usize i = 0; i < current.size(); ++i) {
                        answer.push_back(channels[i]);
                    }
                }
                return edit;
            }
            if (current.is_bool()) {
                if (kit::checkbox(name, {.checked = current.as_bool(), .name = key}, bounds)) {
                    answer = core::json::init_value(!current.as_bool()).to_document();
                    return {.changed = true, .committed = true};
                }
                return {};
            }
            if (key == "alphaMode") {
                usize selected = 0;
                while (selected < MODE_KEYS.size() && MODE_KEYS[selected] != current.as_string()) {
                    ++selected;
                }
                const auto edit = kit::enum_field(name, selected, {.names = MODE_NAMES}, bounds);
                if (edit.committed && selected < MODE_KEYS.size()) {
                    answer = core::json::init_value(MODE_KEYS[selected]).to_document();
                }
                return edit;
            }
            f32 number = current.as_f32();
            kit::number_field_props props = {};
            props.minimum = 0.0;
            if (key != "normalScale" && key != "emissiveStrength") {
                props.maximum = 1.0;
            }
            const auto edit = kit::number_field(name, number, props, bounds);
            if (!std::isfinite(number)) {
                return {.cancelled = true};
            }
            if (edit.changed || edit.committed) {
                answer = core::json::init_value(number).to_document();
            }
            return edit;
        }
    }

    material_properties::material_properties() {
        renderer::material_desc preset = {};
        preset.metallicFactor = 0.0f;
        preset.roughnessFactor = 0.5f;
        mDefaults = material_fields(renderer::material_asset(preset));
    }

    material_properties::~material_properties() = default;

    void material_properties::finish_preview(editor_context &context) {
        if (mPreview && context.renderer() != nullptr) {
            context.renderer()->preview_material({}, {});
        }
        mPreview = false;
    }

    void material_properties::cancel(editor_context &context) {
        if (!mField.empty()) {
            ++mSession;   // An in-flight kit edit must not commit later on a restored target.
            mField.clear();
        }
        finish_preview(context);
    }

    bool material_properties::active(assets::asset_id shown) const {
        return shown == mFile.id && !mField.empty();
    }

    void material_properties::update(editor_context &context, assets::asset_id shown) {
        if (mFile.id.is_null()) {
            return;
        }
        const auto *project = context.project();
        if (shown != mFile.id || !project || project->root_directory() != mProject) {
            cancel(context);
            mRead.reset();
            mPending.reset();
            mFile = {};
            mMaps = {};
            mProblem.clear();
        } else if (context.play().is_editing() != mEditing) {
            cancel(context);
            mEditing = context.play().is_editing();
        } else if (mPreview && mField.empty() && (context.assets() == nullptr ||
          context.assets()->state_of(shown) != assets::asset_state::RELOADING)) {
            finish_preview(context);
        }
    }

    void material_properties::load(editor_context &context, const assets::asset_record &file) {
        auto *jobs = context.engine_context().jobs;
        const auto &database = *context.asset_database();
        const auto path = database.file_path_of(file.id);
        const auto *cache = database.cache();
        const auto place = cache != nullptr ? cooked_place_of(*cache) : std::nullopt;
        const auto *files = dynamic_cast<const core::vfs::native_file_system *>(
          database.mounts()[file.mountIndex].fileSystem
        );
        if (!jobs || !path || !place || !files) {
            mPending.reset();
            mRead.reset();
            mProblem = "Cannot read the material in this project.";
            return;
        }
        mPending = std::make_shared<material_read>();
        mPending->path = database.asset_path_of(file.id).value_or("");
        auto task = [answer = mPending, file, root = files->root(), path = *path, place = *place] {
            if (!core::jobs::is_main_thread()) {
                read_material(*answer, file, root, path, place);
            }
            answer->ready.store(true, std::memory_order_release);
        };
        (void) jobs->schedule(std::move(task), core::jobs::job_priority::LOW);
    }

    void material_properties::commit(
      editor_context &context,
      std::string_view key,
      std::string_view title,
      const core::json::document &value
    ) {
        auto &data = *mRead;
        auto &database = *context.asset_database();
        const auto guard = editor::support::material_guard(data.path, data.source, data.meta);
        const auto args = core::json::object({
          {"asset", mFile.id.to_string()}, {"path", key}, {"value", value}, {"materialEdit", guard}
        });
        // Keep the precise bytes for the next gesture, including fields absent from the cooked copy.
        const auto raw = core::json::document::parse(data.source);
        if (!raw.has_value()) {
            cancel(context);
            return;
        }
        auto updated = editor::support::edit_material(database, raw->root(), data.source, args.root());
        const auto saved = updated.has_value() ? support::run_status(context, "asset.set", args) :
          core::result<void>(updated.get_error());
        if (!saved.has_value()) {
            mProblem = std::format("Could not change {}. {}", title, saved.get_error().message());
            cancel(context);
            mRead.reset();
            return;
        }
        mProblem.clear();
        mField.clear();
        data.source = std::move(*updated);
        if (key.starts_with("textures.")) {
            const auto pointer = std::format("/textures/{}", key.substr(9));
            (void) data.fields.set_pointer(pointer, value.root());
        } else {
            data.fields.set(key, value);
        }
        mAttempt = database.last_import(mFile.id).attempt;
        mFile = database.find(mFile.id).value_or(mFile);
        // A running reload still draws the previous asset. Keep the final sample until it publishes.
        if (mPreview && context.renderer()) {
            const auto latest = renderer::material_asset::parse_json(data.source);
            if (latest.has_value()) {
                context.renderer()->preview_material(mFile.id, latest->desc());
            }
        }
    }

    void material_properties::row(
      editor_context &context,
      kit::property_section &section,
      std::string_view key,
      std::string_view title,
      std::string_view help,
      bool editable
    ) {
        if (!mRead) {
            return;
        }
        const auto fields = mRead->fields.root();
        const auto saved = fields[key];
        const auto initial = mDefaults.root()[key];
        const bool hdr = key == "emissiveFactor";
        const auto formKey = saved.is_array() ? std::format("material.{}", key) : std::string();
        const auto form = saved.is_array() ? colour_form(context, formKey, hdr) : std::string_view();
        if (key == mField && form != mHeldForm) {
            // A live default can change even during a drag. Never carry a preview between two sets of units.
            cancel(context);
        }
        const bool held = key == mField;
        const auto current = held ? mHeld.root() : saved;
        const bool differs = current != initial;
        const property_field_marks marks = {.marks = {.differs = differs}};
        const kit::disabled_scope disabled(!editable);
        const kit::property_row line(section, key, {
          .label = title, .hint = help, .marks = marks.marks, .valueClicks = editable
        });
        const bool alpha = key == "baseColourFactor" && fields["alphaMode"].as_string() != "opaque";
        core::json::document value = {};
        auto edit = material_control(key, current, value, alpha, form, line.line(0));
        if (!editable) {
            return;
        }
        const std::function<bool(const core::json::value &)> fits = [&](const auto &item) {
            return fits_material_row(key, current, item);
        };
        const auto menu = draw_field_menu(clicks_of(line), {
          .name = key,
          .marks = marks,
          .value = current,
          .resets = differs,
          .fits = fits,
          .forms = saved.is_array() ? std::span<const value_form>(COLOUR_FORMS) : std::span<const value_form>(),
          .form = form,
          .hdr = hdr,
          .alpha = alpha,
        });
        if (!menu.form.empty()) {
            const bool follows = menu.form == context.user_settings().colourForm;
            keep_form(context, formKey, follows ? std::string_view() : menu.form);
        }
        if (menu.reset || menu.pasted) {
            value = menu.reset ? core::json::document::from_value(initial) : *menu.pasted;
            edit = {.changed = true, .committed = true};
        }
        if (held) {
            mVisited = true;
        }
        if (edit.cancelled) {
            if (held) {
                mField.clear();
                finish_preview(context);
            }
            return;
        }
        if (edit.committed) {
            if (value.root() == saved) {
                mField.clear();
                finish_preview(context);
            } else {
                commit(context, key, title, value);
            }
        } else if (!edit.changed && edit.started && current.is_array()) {
            // Also track a text edit before it writes, so Play and external changes cancel it as they do a drag.
            mHeld = core::json::document::from_value(current);
            mHeldForm = form;
            mField = key;
            mVisited = true;
        } else if (edit.changed && (current.is_number() || current.is_array())) {
            mHeldForm = form;
            mField = key;
            mVisited = true;
            mHeld = std::move(value);
            if (auto *renderer = context.renderer()) {
                auto live = mRead->fields;
                live.set(key, mHeld);
                const auto preview = renderer::material_asset::parse_json(live.to_string());
                if (preview.has_value()) {
                    renderer->preview_material(mFile.id, preview->desc());
                    mPreview = true;
                }
            }
        }
    }

    void material_properties::texture(
      editor_context &context,
      asset_picker &picker,
      kit::property_section &section,
      std::string_view key,
      std::string_view title,
      std::string_view help,
      bool editable
    ) {
        if (!mRead) {
            return;
        }
        const auto &database = *context.asset_database();
        const auto lookup = [&](std::string_view reference) -> std::optional<assets::asset_record> {
            auto id = core::uuid::parse(reference);
            if (!id && !reference.empty()) {
                id = database.find_by_path(editor::support::normalise_asset_path(reference));
            }
            const auto file = id ? database.find(*id) : std::nullopt;
            if (file && file->type == assets::asset_type_traits<renderer::texture_asset>::id() &&
              file->status == assets::asset_record_status::OK) {
                return file;
            }
            return std::nullopt;
        };
        const auto current = mRead->fields.root()["textures"][key];
        const auto held = lookup(current.as_string());
        const auto name = held ? (held->is_sub_asset() ? held->displayName : held->relativePath) : std::string();
        std::string reference(current.as_string());
        const kit::disabled_scope disabled(!editable);
        const kit::property_row line(section, key, {
          .label = title, .hint = help, .marks = {.differs = !current.is_null()}, .lines = 2, .valueClicks = editable
        });
        const auto dragged = kit::dragged_tile();
        const kit::asset_slot_props props = {
          .icon = TEXTURE_TILE_ICON,
          .display = name,
          .placeholder = "None",
          .missing = !current.is_null() && !held,
          .takesDrop = dragged && lookup(*dragged).has_value(),
          .refusal = "This slot takes a texture."
        };
        const auto edit = picker.draw(
          std::format("{}_slot", key),
          reference,
          props,
          kit::rect{line.line(0).min, line.line(1).max},
          {.type = asset_picker::TEXTURE, .revision = mSession}
        );
        bool changed = edit != asset_picker::change::NONE;
        if (!editable) {
            return;
        }
        const auto clicks = clicks_of(line);
        if (clicks.menu) {
            kit::open_popup("slot_menu");
        }
        const auto copy = [&] {
            kit::set_clipboard_text(core::json::document::from_value(current).to_string());
        };
        if (clicks.copy) {
            copy();
        }
        const kit::context_menu menu("slot_menu", {.target = kit::context_target::NONE});
        if (menu.open() || clicks.paste) {
            const auto paste = core::json::document::parse(kit::clipboard_text());
            const bool fits = paste.has_value() &&
              (paste->root().is_null() || lookup(paste->root().as_string()).has_value());
            if (menu.open()) {
                const bool assigned = !current.is_null();
                const bool clear = kit::menu_item("clear_texture", {.label = "Clear", .enabled = assigned});
                if (kit::menu_item("reset_texture", {.label = "Reset to Default", .enabled = assigned}) || clear) {
                    reference.clear();
                    changed = true;
                }
                if (kit::menu_item("copy_texture", {.label = "Copy Value"})) {
                    copy();
                }
            }
            if ((clicks.paste || kit::menu_item("paste_texture", {.label = "Paste Value", .enabled = fits})) && fits) {
                reference = paste->root().as_string();
                changed = true;
            }
        }
        if (!changed) {
            return;
        }
        const auto next = lookup(reference);
        if (!reference.empty() && !next) {
            mProblem = "Choose a texture in Assets or enter its path.";
            return;
        }
        core::json::document value = {};
        if (next) {
            value = core::json::init_value(next->id.to_string()).to_document();
        }
        if (value.root() != current) {
            commit(context, std::format("textures.{}", key), title, value);
        }
    }

    void material_properties::map_warning(
      editor_context &context,
      kit::property_section &section,
      usize index,
      const import_changes &changes,
      bool editable
    ) {
        constexpr std::array<std::string_view, 3> MAPS = {"metallicRoughness", "normal", "occlusion"};
        if (!mRead) {
            return;
        }
        const auto key = MAPS[index];
        const auto id = core::uuid::parse(mRead->fields.root()["textures"][key].as_string());
        const auto &database = *context.asset_database();
        const auto file = id ? database.find(*id) : std::nullopt;
        auto &info = mMaps[index];
        if (!file || file->status != assets::asset_record_status::OK ||
          file->type != assets::asset_type_traits<renderer::texture_asset>::id()) {
            info.reset();
            return;
        }
        if (!info || info->id != *id || info->payload != file->payloadHash) {
            const auto *cache = database.cache();
            const auto place = cache ? cooked_place_of(*cache) : std::nullopt;
            auto *jobs = context.engine_context().jobs;
            if (!place || !jobs) {
                return;
            }
            info = std::make_shared<material_map>();
            info->id = *id;
            info->payload = file->payloadHash;
            const auto *native = dynamic_cast<const core::vfs::native_file_system *>(
              database.mounts()[file->mountIndex].fileSystem
            );
            const auto source = database.file_path_of(*id);
            const auto root = native ? std::optional(native->root()) : std::nullopt;
            const bool primary = !file->is_sub_asset() && file->importerId == renderer::TEXTURE_IMPORTER_ID;
            auto task = [answer = info, place = *place, root, source, primary] {
                if (!core::jobs::is_main_thread()) {
                    if (primary && root && source) {
                        // A texture without mips may be huge. Read its import setting, never its pixels.
                        core::vfs::native_file_system files(*root, true);
                        const auto meta = assets::read_asset_meta(files, assets::meta_path_of(*source));
                        if (meta.has_value() && meta->id == answer->id &&
                          meta->importerId == renderer::TEXTURE_IMPORTER_ID) {
                            const auto settings = renderer::texture_import_settings::from_json(meta->settings.root());
                            answer->srgb = settings.has_value() &&
                              settings->colourSpace == renderer::texture_colour_space::SRGB;
                        }
                        answer->ready.store(true, std::memory_order_release);
                        return;
                    }
                    auto cooked = open_cooked_file(place, answer->id, answer->payload);
                    if (cooked.has_value()) {
                        // The smallest mip carries the cooked colour space, even for a model part.
                        const auto map = renderer::texture_asset::read_preview(*cooked->file, cooked->payloadOffset, 1);
                        answer->srgb = map.has_value() && map->colour_space() == renderer::texture_colour_space::SRGB;
                    }
                }
                answer->ready.store(true, std::memory_order_release);
            };
            (void) jobs->schedule(std::move(task), core::jobs::job_priority::LOW);
        }
        if (!info->ready.load(std::memory_order_acquire) || !info->srgb) {
            return;
        }
        const bool waiting = changes.options(*id).root().size() != 0;
        const auto &mount = database.mounts()[file->mountIndex];
        const bool local = !mount.readOnly && mount.fileSystem == &database.vfs() && !file->is_sub_asset() &&
          file->importerId == renderer::TEXTURE_IMPORTER_ID;
        const auto hint = waiting ? "Resolve the waiting import settings first." :
          local ? "This texture uses sRGB. Switching to linear data affects every use of this texture." :
          "This texture uses sRGB. Its source cannot be changed here.";
        {
            const kit::property_row line(section, std::format("warning_{}", key), {
              .label = "sRGB Data Map", .hint = hint, .lines = 1
            });
            const kit::disabled_scope disabled(!editable || waiting || !local);
            if (kit::button(std::format("fix_{}", key), {.label = "Use Linear"}, line.line(0))) {
                mFix = *id;
                mFixPath = database.asset_path_of(*id).value_or("");
            }
        }
        const auto text = waiting || !local ? hint : "This texture uses sRGB. This map needs linear data.";
        section.note(text, kit::colour_token::WARNING);
    }

    bool material_properties::can_copy(const assets::asset_record &part) const {
        return part.is_sub_asset() && part.id == mFile.id && part.parentId == mFile.parentId &&
          part.payloadHash == mFile.payloadHash && part.relativePath == mFile.relativePath && mRead &&
          !mPending && mRead->fields.root().is_object();
    }

    assets::asset_id material_properties::copy(editor_context &context) {
        const auto &database = *context.asset_database();
        const auto model = database.asset_path_of(mFile.parentId);
        if (!model) {
            mProblem = "The model is no longer available.";
            return {};
        }
        // The label came from a foreign file. Use it only as a single portable filename.
        const auto &name = mFile.displayName;
        const auto stem = !name.empty() && name.size() <= 180 && name.find('#') == std::string::npos &&
          core::vfs::path_utils::is_portable_name(name) ? std::string_view(name) : std::string_view("Material");
        const auto folder = model->substr(0, model->rfind('/') + 1);
        auto &files = context.filesystem();
        for (u32 index = 1; index <= 1000; ++index) {
            const auto suffix = index == 1 ? std::string() : std::format(" {}", index);
            const auto path = std::format("{}{}{}.cmat", folder, stem, suffix);
            if (database.find_by_path(path) || files.exists(path) || files.exists(assets::meta_path_of(path))) {
                continue;
            }
            const auto from = core::json::object({
              {"uuid", mFile.id.to_string()}, {"parent", mFile.parentId.to_string()},
              {"model", *model}, {"payload", std::to_string(mFile.payloadHash)}
            });
            auto result = support::run_command(context, "asset.create_material", core::json::object({
              {"path", path}, {"copyFrom", from}
            }));
            if (!result.has_value()) {
                mProblem = result.get_error().message();
                return {};
            }
            return core::uuid::parse(result->root()["uuid"].as_string()).value_or(assets::asset_id{});
        }
        mProblem = "No free name for a material copy beside this model.";
        return {};
    }

    assets::asset_id material_properties::take_fix() {
        return std::exchange(mFix, assets::asset_id{});
    }

    void material_properties::fix(editor_context &context, const import_changes &changes, assets::asset_id texture) {
        const auto *database = context.asset_database();
        if (database == nullptr || !mRead || mFile.id.is_null() || changes.options(texture).root().size() != 0 ||
          database->asset_path_of(texture) != mFixPath || database->last_import(mFile.id).attempt != mAttempt) {
            return;
        }
        const auto path = database->file_path_of(texture);
        if (!path || is_read_only_file(database->vfs(), assets::meta_path_of(*path))) {
            mProblem = "The texture import settings are read-only.";
            return;
        }
        const auto result = support::run_status(context, "asset.import", core::json::object({
          {"source", mFixPath}, {"expectedUuid", texture.to_string()},
          {"expectedImporter", renderer::TEXTURE_IMPORTER_ID},
          {"options", core::json::object({{"colourSpace", "linear"}})}
        }));
        mProblem = result.has_value() ? "" : result.get_error().message();
    }

    void material_properties::draw(
      editor_context &context,
      asset_picker &picker,
      kit::property_grid &grid,
      const assets::asset_record &file,
      u64 attempt,
      const import_changes &changes,
      bool editable
    ) {
        update(context, file.id);
        if (file.id != mFile.id || file.payloadHash != mFile.payloadHash || attempt != mAttempt ||
          file.status != mFile.status || file.relativePath != mFile.relativePath || (!mRead && !mPending)) {
            if (!mField.empty()) {
                mProblem = "The material changed while you were editing it. Check the new values.";
            } else if (file.id != mFile.id || mRead) {
                mProblem.clear();
            }
            cancel(context);
            ++mSession;
            mEditing = context.play().is_editing();
            mProject = context.project()->root_directory();
            mFile = file;
            mAttempt = attempt;
            load(context, file);
        }
        // Keep this file's rows in the layout through Undo. Only a published answer may be edited.
        if (mPending && mPending->ready.load(std::memory_order_acquire)) {
            if (!mPending->fields.root().is_object() && mPending->problem.empty() &&
              file.status == assets::asset_record_status::OK) {
                load(context, file);   // The scheduler ran the job inline with no worker available.
            } else {
                mRead = std::move(mPending);
            }
        }
        if (!mRead) {
            kit::label({.text = "Reading Material…"});
            return;
        }
        auto &data = *mRead;
        if (!mPending && mProblem.empty()) {
            mProblem = data.problem;
        }
        if (!data.fields.root().is_object()) {
            return;
        }
        editable = editable && !mPending && data.writable;
        mVisited = false;
        {
            kit::property_section surface(grid, "surface", {.title = "Surface"});
            if (surface.open()) {
                const kit::id_scope source(std::format("{}-{}", file.id.to_string(), mSession));
                row(context, surface, "baseColourFactor", "Colour", "Tint the surface and its texture.", editable);
                texture(context, picker, surface,
                  "baseColour", "Colour Texture", "Tint the surface with a picture.", editable);
                row(context, surface, "metallicFactor", "Metal", "Set how much the surface acts like metal.", editable);
                row(context, surface, "roughnessFactor", "Roughness", "Soften reflections as this rises.", editable);
                texture(context, picker, surface, "metallicRoughness", "Metal and Roughness Texture",
                  "Green sets roughness and blue sets metal.", editable);
                map_warning(context, surface, 0, changes, editable);
                texture(context, picker, surface,
                  "normal", "Normal Texture", "Add fine surface detail to lighting.", editable);
                map_warning(context, surface, 1, changes, editable);
                row(context, surface, "normalScale", "Strength", "Set the strength of the normal map.", editable);
                texture(context, picker, surface, "occlusion", "Occlusion Texture",
                  "The red channel darkens indirect light.", editable);
                map_warning(context, surface, 2, changes, editable);
                row(context, surface, "occlusionStrength", "Strength", "Darken crevices in indirect light.", editable);
            }
        }
        {
            kit::property_section glow(grid, "glow", {.title = "Glow"});
            if (glow.open()) {
                const kit::id_scope source(std::format("{}-{}", file.id.to_string(), mSession));
                row(context, glow, "emissiveFactor", "Colour", "Choose the light the surface gives off.", editable);
                row(context, glow, "emissiveStrength", "Strength", "Multiply the brightness of the glow.", editable);
                texture(context, picker, glow, "emissive", "Texture", "Use a picture to vary the glow.", editable);
            }
        }
        {
            kit::property_section transparency(grid, "transparency", {.title = "Transparency"});
            if (transparency.open()) {
                const kit::id_scope source(std::format("{}-{}", file.id.to_string(), mSession));
                row(context, transparency, "alphaMode", "Mode", "Choose how the surface uses opacity.", editable);
                if (mRead && mRead->fields.root()["alphaMode"].as_string() == "mask") {
                    row(context, transparency, "alphaCutoff", "Cut Out Below",
                      "Hide pixels with less opacity than this.", editable);
                }
                row(context, transparency, "doubleSided", "Both Sides", "Draw both sides of each face.", editable);
                row(context, transparency, "unlit", "Unlit", "Show the colour without scene lighting.", editable);
            }
        }
        if (!mVisited && !mField.empty()) {
            cancel(context);
        }
    }
}

#endif
