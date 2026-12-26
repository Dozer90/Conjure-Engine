#include "editor/ui/panels/material_properties.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/core/commands/material_edit.h"
#include "editor/core/undo_payload_store.h"
#include "editor/ui/cooked_files.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/ui_common.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/renderer.h"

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
                }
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
          kit::rect bounds
        ) {
            const auto name = std::format("{}_value", key);
            if (current.is_array()) {
                std::array<f32, 4> channels = {};
                for (usize i = 0; i < current.size(); ++i) {
                    channels[i] = current[i].as_f32();
                }
                const auto visible = alpha ? current.size() : usize{3};
                const kit::colour_swatch_props props = {.alpha = alpha, .hdr = key == "emissiveFactor"};
                const auto edit = kit::colour_swatch(name, std::span(channels).first(visible), props, bounds);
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
        data.fields.set(key, value);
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
        auto edit = material_control(key, current, value, alpha, line.line(0));
        if (!editable) {
            return;
        }
        const std::function<bool(const core::json::value &)> fits = [&](const auto &item) {
            return fits_material_row(key, current, item);
        };
        const auto menu = draw_field_menu(clicks_of(line), {
          .name = key, .marks = marks, .value = current, .resets = differs, .fits = fits
        });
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
        } else if (edit.changed && (current.is_number() || current.is_array())) {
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

    void material_properties::draw(
      editor_context &context,
      kit::property_grid &grid,
      const assets::asset_record &file,
      u64 attempt,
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
                row(context, surface, "metallicFactor", "Metal", "Set how much the surface acts like metal.", editable);
                row(context, surface, "roughnessFactor", "Roughness", "Soften reflections as this rises.", editable);
                row(context, surface, "normalScale", "Strength", "Set the strength of the normal map.", editable);
                row(context, surface, "occlusionStrength", "Strength", "Darken crevices in indirect light.", editable);
            }
        }
        {
            kit::property_section glow(grid, "glow", {.title = "Glow"});
            if (glow.open()) {
                const kit::id_scope source(std::format("{}-{}", file.id.to_string(), mSession));
                row(context, glow, "emissiveFactor", "Colour", "Choose the light the surface gives off.", editable);
                row(context, glow, "emissiveStrength", "Strength", "Multiply the brightness of the glow.", editable);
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
