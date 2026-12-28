#include "conjure/engine/project.h"

#include "engine/export_folder.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "engine/subsystems/audio_subsystem.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "engine/subsystems/physics_subsystem.h"
#endif

#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/log_category.h"

#include "conjure/text/font_document.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/ui/register.h"

#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <span>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    using core::json::value;

    [[nodiscard]] std::filesystem::path project_path_from_text(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    [[nodiscard]] std::string project_path_text(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    constexpr std::string_view ICON_KEY = "icon";

    /// <summary>
    /// The top-level keys the schema knows; everything else is preserved in extensions.
    /// </summary>
    constexpr std::array<std::string_view, 20> KNOWN_KEYS = {
        "schema_version", "name", "version", "engine_version", "assets_root", "cooked_root", "startup_scene",
        ICON_KEY, "cooked", "modules", "window", "time", "physics", "rendering", "audio", "assets", "scripting", "ui",
        "layers", "runtime_components",
    };

    [[nodiscard]] core::error invalid(std::string_view pointer, std::string_view reason) {
        return core::make_error(engine_error::PROJECT_INVALID, std::format("project.json {}: {}", pointer, reason));
    }

    /// <summary>
    /// Reads an optional member into 'target'; a present member of the wrong type is PROJECT_INVALID.
    /// </summary>
    [[nodiscard]] core::result<void> read_string(const value &object, std::string_view key, std::string &target) {
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_string()) {
            return invalid(key, "expected a string");
        }
        target = std::string(member.as_string());
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_path(
      const value &object,
      std::string_view key,
      std::filesystem::path &target
    ) {
        std::string text = {};
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_string(object, key, text));
        target = project_path_from_text(text);
        return core::result<void>::success();
    }

    /// <summary>
    /// Reads an optional boolean; errors name 'pointer', or 'key' when it is empty.
    /// </summary>
    [[nodiscard]] core::result<void> read_bool(
      const value &object,
      std::string_view key,
      bool &target,
      std::string_view pointer = {}
    ) {
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_bool()) {
            return invalid(pointer.empty() ? key : pointer, "expected a boolean");
        }
        target = member.as_bool();
        return core::result<void>::success();
    }

    /// <summary>
    /// Reads an optional non-negative integer that fits 32 bits; errors name 'pointer', or 'key' when it is empty.
    /// </summary>
    [[nodiscard]] core::result<void> read_u32(
      const value &object,
      std::string_view key,
      u32 &target,
      std::string_view pointer = {}
    ) {
        const std::string_view named = pointer.empty() ? key : pointer;
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        const u64 wide = member.is_integer() ? member.as_u64(std::numeric_limits<u64>::max()) :
          std::numeric_limits<u64>::max();
        if (wide > std::numeric_limits<u32>::max()) {
            return invalid(named, std::format(
              "expected a whole number from 0 to {}", std::numeric_limits<u32>::max()
            ));
        }
        target = static_cast<u32>(wide);
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_f32(const value &object, std::string_view key, f32 &target) {
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_number()) {
            return invalid(key, "expected a number");
        }
        const f32 parsed = member.as_f32(std::numeric_limits<f32>::quiet_NaN());
        if (!std::isfinite(parsed)) {
            return invalid(key, "expected a finite number");
        }
        target = parsed;
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_vec3(const value &object, std::string_view key, math::vec3 &target) {
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_array() || member.size() != 3) {
            return invalid(key, "expected an array of three numbers");
        }
        for (usize index = 0; index < 3; ++index) {
            const value component = member[index];
            if (!component.is_number()) {
                return invalid(key, "expected an array of three numbers");
            }
            // as_f32's fallback stands for a value outside the f32 range: refuse it, as read_f32 does.
            const f32 parsed = component.as_f32(std::numeric_limits<f32>::quiet_NaN());
            if (!std::isfinite(parsed)) {
                return invalid(key, "expected an array of three finite numbers");
            }
            target[static_cast<glm::length_t>(index)] = parsed;
        }
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<value> read_object(const value &parent, std::string_view key) {
        const value member = parent[key];
        if (member.is_valid() && !member.is_object()) {
            return invalid(key, "expected an object");
        }
        return member;
    }

    [[nodiscard]] core::result<void> read_strings(
      const value &object,
      std::string_view key,
      std::vector<std::string> &target
    ) {
        const value member = object[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_array()) {
            return invalid(key, "expected an array of strings");
        }
        target.clear();
        for (const value item : member) {
            if (!item.is_string()) {
                return invalid(key, "expected an array of strings");
            }
            target.emplace_back(item.as_string());
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The identity rule of one "runtime_components" entry: a listed file carries its file identity ("fnv1a64:" and
    /// 16 lower-case hexadecimal digits), an entry without a file is a system component ("system"), and the game
    /// module and conjure_freetype ship with the game, so they are never system components.
    /// </summary>
    [[nodiscard]] core::result<void> check_runtime_identity(
      std::string_view name,
      std::string_view file,
      const core::runtime_component_listing &entry
    ) {
        constexpr std::string_view FILE_IDENTITY_PREFIX = "fnv1a64:";
        constexpr usize FILE_IDENTITY_DIGITS = 16;
        if (file.empty()) {
            if (entry.identity != core::runtime_loading::SYSTEM_IDENTITY) {
                return invalid(
                  "runtime_components",
                  std::format("'{}' lists no file, so its identity must be \"system\", not '{}'", name, entry.identity)
                );
            }
            if (entry.component == core::runtime_component::GAME_MODULE
                || entry.component == core::runtime_component::FREETYPE) {
                return invalid("runtime_components", std::format("'{}' ships with the game and names its file", name));
            }
            return core::result<void>::success();
        }
        const std::string_view identity = entry.identity;
        const bool isFileIdentity = identity.starts_with(FILE_IDENTITY_PREFIX)
          && identity.size() == FILE_IDENTITY_PREFIX.size() + FILE_IDENTITY_DIGITS
          && std::ranges::all_of(identity.substr(FILE_IDENTITY_PREFIX.size()), [](char digit) {
                 return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
             });
        if (!isFileIdentity) {
            return invalid(
              "runtime_components",
              std::format("'{}' has the identity '{}', not \"fnv1a64:\" and 16 hexadecimal digits", file, identity)
            );
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// "runtime_components" of a cooked project (an export's list, conjure/core/runtime_loading.h): an array of
    /// objects with a known "component" name, a "file" relative to the project root that stays below it ("" for a
    /// system component) and an "identity" that check_runtime_identity() accepts. Absent leaves 'target' empty
    /// (nullopt).
    /// </summary>
    [[nodiscard]] core::result<void> read_runtime_components(
      const value &root,
      std::optional<std::vector<core::runtime_component_listing>> &target
    ) {
        const value member = root["runtime_components"];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_array()) {
            return invalid("runtime_components", "expected an array of objects");
        }
        std::vector<core::runtime_component_listing> listed = {};
        for (const value item : member) {
            if (!item.is_object()) {
                return invalid("runtime_components", "expected an array of objects");
            }
            std::string name = {};
            std::string file = {};
            core::runtime_component_listing entry = {};
            CONJURE_TRY(read_string(item, "component", name));
            CONJURE_TRY(read_string(item, "file", file));
            CONJURE_TRY(read_string(item, "identity", entry.identity));
            const std::optional<core::runtime_component> component = core::runtime_component_from_name(name);
            if (!component.has_value()) {
                return invalid("runtime_components", std::format("'{}' is not a runtime component", name));
            }
            entry.component = component.value();
            entry.file = project_path_from_text(file).lexically_normal();
            const bool escapes = !file.empty()
              && (entry.file.is_absolute() || entry.file.has_root_name() || entry.file.has_root_directory()
                  || *entry.file.begin() == ".." || entry.file == "." || !entry.file.has_filename());
            if (escapes) {
                return invalid("runtime_components", std::format("'{}' is not a file below the project root", file));
            }
            CONJURE_TRY(check_runtime_identity(name, file, entry));
            listed.push_back(std::move(entry));
        }
        target = std::move(listed);
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_modules(const value &root, modules_settings &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "modules"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        std::vector<std::string> paths = {};
        const value searchPaths = section["search_paths"];
        if (searchPaths.is_valid()) {
            CONJURE_TRY(read_strings(section, "search_paths", paths));
            settings.searchPaths.clear();
            for (const std::string &text : paths) {
                settings.searchPaths.push_back(project_path_from_text(text));
            }
        }
        CONJURE_TRY(read_bool(section, "engine_plugins", settings.enginePlugins));
        CONJURE_TRY(read_strings(section, "required", settings.required));
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_window(const value &root, window_settings &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "window"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_string(section, "title", settings.title));
        CONJURE_TRY(read_u32(section, "width", settings.width));
        CONJURE_TRY(read_u32(section, "height", settings.height));
        CONJURE_TRY(read_bool(section, "fullscreen", settings.fullscreen));
        CONJURE_TRY(read_bool(section, "resizable", settings.resizable));
        CONJURE_TRY(read_bool(section, "vsync", settings.vsync));
        if (section["aspect_ratio"].is_valid()) {
            std::string text = {};
            CONJURE_TRY(read_string(section, "aspect_ratio", text));
            const core::result<aspect_ratio> parsed = parse_aspect_ratio(text);
            if (!parsed.has_value()) {
                return invalid("window/aspect_ratio", parsed.get_error().message());
            }
            settings.aspectRatio = parsed.value();
        }
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_time(const value &root, time_settings &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "time"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        const value fixedHz = section["fixed_hz"];
        if (fixedHz.is_valid()) {
            if (!fixedHz.is_number() || fixedHz.as_f64() <= 0.0) {
                return invalid("time/fixed_hz", "expected a positive number");
            }
            settings.fixedDeltaSeconds = static_cast<f32>(1.0 / fixedHz.as_f64());
        }
        CONJURE_TRY(read_f32(section, "max_frame_delta_seconds", settings.maxFrameDeltaSeconds));
        CONJURE_TRY(read_u32(section, "max_fixed_steps_per_frame", settings.maxFixedStepsPerFrame));
        CONJURE_TRY(read_f32(section, "time_scale", settings.timeScale));
        CONJURE_TRY(read_f32(section, "forced_frame_delta_seconds", settings.forcedFrameDeltaSeconds));
        CONJURE_TRY(read_bool(section, "interpolate_physics", settings.interpolatePhysics));
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_physics(const value &root, project_description &description) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "physics"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        description.physicsSection = core::json::document::from_value(section);
        CONJURE_TRY(read_bool(section, "enabled", description.physics.enabled));
        CONJURE_TRY(read_vec3(section, "gravity", description.physics.gravity));
        CONJURE_TRY(read_u32(section, "max_bodies", description.physics.maxBodies));
        return core::result<void>::success();
    }

    /// <summary>
    /// Reads "gpu_validation": "off", "debug_layer" or "gpu_based". A boolean is the format before code sweep
    /// F458, when true turned on GPU-based validation and false nothing: true reads as GPU_BASED and false as OFF.
    /// </summary>
    [[nodiscard]] core::result<void> read_gpu_validation(const value &section, gpu_validation_level &target) {
        const value member = section["gpu_validation"];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (member.is_bool()) {
            target = member.as_bool() ? gpu_validation_level::GPU_BASED : gpu_validation_level::OFF;
            return core::result<void>::success();
        }
        if (!member.is_string()) {
            return invalid("rendering/gpu_validation", "expected \"off\", \"debug_layer\" or \"gpu_based\"");
        }
        core::result<gpu_validation_level> parsed = parse_gpu_validation_level(member.as_string());
        if (!parsed.has_value()) {
            return invalid("rendering/gpu_validation", parsed.get_error().message());
        }
        target = parsed.value();
        return core::result<void>::success();
    }

    // project.json "rendering.defaults.anti_aliasing" is the anti-aliasing group of the rendering defaults, read by
    // the renderer subsystem like the other groups (render_settings.h; anti-aliasing design 2.5, lane L8). Projects
    // saved before the group joined the defaults hold it as "rendering.anti_aliasing", its sample count named "msaa".
    constexpr std::string_view DEFAULTS_KEY = "defaults";
    constexpr std::string_view ANTI_ALIASING_KEY = "anti_aliasing";
    constexpr std::string_view LEGACY_MSAA_KEY = "msaa";
    constexpr std::string_view MSAA_SAMPLE_COUNT_KEY = "msaa_sample_count";

    /// <summary>
    /// What move_legacy_anti_aliasing did with a legacy "anti_aliasing" member, for parse() to report.
    /// </summary>
    enum class legacy_anti_aliasing_move : u8 {
        NONE = 0,                       // the section has no legacy member
        MOVED,                          // moved into "defaults", "msaa" renamed "msaa_sample_count"
        MOVED_WITHOUT_MSAA,             // moved, its "msaa" dropped for its own "msaa_sample_count"
        DROPPED_FOR_DEFAULTS,           // dropped: "defaults.anti_aliasing" is there and wins
        KEPT_BESIDE_DEFAULTS            // left in place: "defaults" is present and not an object
    };

    /// <summary>
    /// The legacy "rendering.anti_aliasing" value in the form of "rendering.defaults.anti_aliasing": an object with
    /// its "msaa" member renamed "msaa_sample_count" in place (dropped when the object also has
    /// "msaa_sample_count", which wins) and every other member as it was; any other value is copied as it is, for
    /// the renderer to refuse at "rendering/defaults/anti_aliasing".
    /// </summary>
    [[nodiscard]] core::json::document defaults_form_of_legacy_anti_aliasing(const value &legacy) {
        if (!legacy.is_object()) {
            return core::json::document::from_value(legacy);
        }
        const bool hasNewCount = legacy.contains(MSAA_SAMPLE_COUNT_KEY);
        core::json::document group = core::json::document::object();
        for (const core::json::member &entry : legacy.members()) {
            if (entry.key != LEGACY_MSAA_KEY) {
                group.set(entry.key, entry.item);
                continue;
            }
            if (!hasNewCount) {
                group.set(MSAA_SAMPLE_COUNT_KEY, entry.item);
            }
        }
        return group;
    }

    /// <summary>
    /// Moves a legacy "anti_aliasing" member of a rendering section into "defaults" (defaults_form_of_legacy_
    /// anti_aliasing), so the renderer reads it and the file is written with the group in its new home only. A
    /// "defaults.anti_aliasing" already there wins and the legacy member is dropped. A null or absent "defaults"
    /// becomes an object holding the group. A "defaults" that is present and not an object cannot take the group:
    /// both are left as they are, and the renderer reports that "defaults" at "rendering/defaults". Logs nothing:
    /// to_json() runs it on every save, and parse() reports the returned outcome.
    /// </summary>
    [[nodiscard]] legacy_anti_aliasing_move move_legacy_anti_aliasing(core::json::document &rendering) {
        const value section = rendering.root();
        if (!section.is_object() || !section.contains(ANTI_ALIASING_KEY)) {
            return legacy_anti_aliasing_move::NONE;
        }
        const value defaults = section[DEFAULTS_KEY];
        const bool defaultsUsable = !defaults.is_valid() || defaults.is_null() || defaults.is_object();
        if (!defaultsUsable) {
            return legacy_anti_aliasing_move::KEPT_BESIDE_DEFAULTS;
        }
        core::json::document movedDefaults = core::json::document::object();
        if (defaults.is_object()) {
            movedDefaults = core::json::document::from_value(defaults);
        }
        legacy_anti_aliasing_move outcome = legacy_anti_aliasing_move::DROPPED_FOR_DEFAULTS;
        if (!movedDefaults.root().contains(ANTI_ALIASING_KEY)) {
            const value legacy = section[ANTI_ALIASING_KEY];
            const bool msaaDropped = legacy.is_object() && legacy.contains(LEGACY_MSAA_KEY)
              && legacy.contains(MSAA_SAMPLE_COUNT_KEY);
            outcome = msaaDropped ? legacy_anti_aliasing_move::MOVED_WITHOUT_MSAA : legacy_anti_aliasing_move::MOVED;
            movedDefaults.set(ANTI_ALIASING_KEY, defaults_form_of_legacy_anti_aliasing(legacy));
        }
        rendering.set(DEFAULTS_KEY, movedDefaults);
        rendering.erase(ANTI_ALIASING_KEY);
        return outcome;
    }

    /// <summary>
    /// Logs one WARN for a legacy "rendering.anti_aliasing" that parse() moved, dropped or had to leave in place, so a
    /// renderer error naming "rendering/defaults/anti_aliasing" can be traced to the key the file holds.
    /// </summary>
    void report_legacy_anti_aliasing(legacy_anti_aliasing_move outcome, std::string_view fileName) {
        switch (outcome) {
            case legacy_anti_aliasing_move::NONE: {
                return;
            }
            case legacy_anti_aliasing_move::MOVED: {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "{}: rendering.anti_aliasing is read as rendering.defaults.anti_aliasing (msaa as "
                  "msaa_sample_count); save the project to write it there", fileName
                );
                return;
            }
            case legacy_anti_aliasing_move::MOVED_WITHOUT_MSAA: {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "{}: rendering.anti_aliasing is read as rendering.defaults.anti_aliasing; its msaa is "
                  "ignored because it also has msaa_sample_count; save the project to write it there", fileName
                );
                return;
            }
            case legacy_anti_aliasing_move::DROPPED_FOR_DEFAULTS: {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "{}: rendering.anti_aliasing is ignored because rendering.defaults.anti_aliasing is set", fileName
                );
                return;
            }
            case legacy_anti_aliasing_move::KEPT_BESIDE_DEFAULTS: {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "{}: rendering.anti_aliasing is ignored because rendering.defaults is not an object to "
                  "move it into", fileName
                );
                return;
            }
        }
    }

    /// <summary>
    /// Reads the engine's keys of "rendering" and keeps the whole section raw, like physics: "defaults" is read by
    /// the renderer subsystem and checked by the export, never here, because the project knows no renderer type. A
    /// legacy "anti_aliasing" member is first moved into "defaults", dropped when "defaults" already has one, or kept
    /// beside a "defaults" that is not an object, with one WARN in each case unless 'warnings' is QUIET
    /// (move_legacy_anti_aliasing).
    /// </summary>
    [[nodiscard]] core::result<void> read_rendering(
      const value &root,
      project_description &description,
      project_parse_warnings warnings,
      std::string_view fileName
    ) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "rendering"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        description.renderingSection = core::json::document::from_value(section);
        const legacy_anti_aliasing_move legacyMove = move_legacy_anti_aliasing(description.renderingSection);
        if (warnings == project_parse_warnings::LOG) {
            report_legacy_anti_aliasing(legacyMove, fileName);
        }
        rendering_settings &settings = description.rendering;
        CONJURE_TRY(read_bool(section, "enabled", settings.enabled));
        std::string backend = {};
        CONJURE_TRY(read_string(section, "backend", backend));
        if (!backend.empty()) {
            core::result<rhi_backend_choice> parsed = parse_rhi_backend_choice(backend);
            if (!parsed.has_value()) {
                return invalid("rendering/backend", parsed.get_error().message());
            }
            settings.backend = parsed.value();
        }
        CONJURE_TRY(read_gpu_validation(section, settings.gpuValidation));
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_audio(const value &root, audio_config &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "audio"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_bool(section, "enabled", settings.enabled));
        std::string backend = {};
        CONJURE_TRY(read_string(section, "backend", backend));
        if (!backend.empty()) {
            core::result<audio_backend_choice> parsed = parse_audio_backend_choice(backend);
            if (!parsed.has_value()) {
                return invalid("audio/backend", parsed.get_error().message());
            }
            settings.backend = parsed.value();
        }
        CONJURE_TRY(read_u32(section, "sample_rate", settings.sampleRate));
        CONJURE_TRY(read_string(section, "device", settings.deviceName));
        CONJURE_TRY(read_f32(section, "master_gain", settings.masterGain));
        CONJURE_TRY(read_f32(section, "doppler_factor", settings.dopplerFactor));
        CONJURE_TRY(read_f32(section, "speed_of_sound", settings.speedOfSound));
        const value groups = section["groups"];
        if (groups.is_valid()) {
            if (!groups.is_array()) {
                return invalid("audio/groups", "expected an array of objects");
            }
            settings.groups.clear();
            for (const value item : groups) {
                if (!item.is_object()) {
                    return invalid("audio/groups", "expected an array of objects");
                }
                audio_group_setting group = {};
                CONJURE_TRY(read_string(item, "name", group.name));
                CONJURE_TRY(read_string(item, "parent", group.parent));
                CONJURE_TRY(read_f32(item, "gain", group.gain));
                if (group.name.empty()) {
                    return invalid("audio/groups", "every group needs a name");
                }
                settings.groups.push_back(std::move(group));
            }
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// "scheme://path" with the part after the scheme made lexically normal, or nullopt when 'given' has no scheme or
    /// names no file inside its mount. The file is not looked up.
    /// </summary>
    [[nodiscard]] std::optional<std::string> asset_path_text(std::string_view given) {
        using split_result = std::pair<std::string_view, std::string_view>;
        const core::result<split_result> parts = core::vfs::mount_table::split(given);
        if (!parts.has_value()) {
            return std::nullopt;
        }
        // The rest is read by the file system's own rules, the same on every platform: backslashes are separators,
        // a drive letter or a leading separator is a root, and the text is never converted from UTF-8.
        const std::string rest = core::vfs::path_utils::normalize(parts.value().second);
        if (rest.empty() || rest == ".." || rest.starts_with("../")
            || core::vfs::path_utils::is_absolute(rest)) {
            return std::nullopt;
        }
        return std::format("{}://{}", parts.value().first, rest);
    }

    [[nodiscard]] core::result<void> read_assets(const value &root, project_description &description) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "assets"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_bool(section, "hot_reload", description.assets.hotReload));
        const value listed = section["always_include"];
        if (!listed.is_valid()) {
            return core::result<void>::success();
        }
        constexpr std::string_view POINTER = "assets/always_include";
        if (!listed.is_array()) {
            return invalid(POINTER, "expected an array of asset paths");
        }
        std::vector<std::string> paths = {};
        for (const value item : listed) {
            // Counted as a person does. A list can be long, and an entry that is no text shows nothing to look for.
            const usize place = paths.size() + 1;
            if (!item.is_string()) {
                return invalid(POINTER, std::format("entry {} of the list is not text; expected an asset path", place));
            }
            std::optional<std::string> path = asset_path_text(item.as_string());
            if (!path.has_value()) {
                return invalid(
                  POINTER,
                  std::format(
                    "entry {} of the list, '{}', is no asset path (expected one such as "
                    "assets://scenes/name.scene.json)",
                    place,
                    item.as_string()
                  )
                );
            }
            paths.push_back(std::move(*path));
        }
        description.alwaysInclude = std::move(paths);
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> read_scripting(const value &root, scripting_settings &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "scripting"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_bool(section, "enabled", settings.enabled));
        CONJURE_TRY(read_bool(section, "required", settings.required));
        CONJURE_TRY(read_path(section, "assembly", settings.gameAssembly));
        CONJURE_TRY(read_bool(section, "hot_reload", settings.hotReload));
        std::string mode = {};
        CONJURE_TRY(read_string(section, "export_mode", mode));
        if (!mode.empty()) {
            core::result<script_export_mode> parsed = parse_script_export_mode(mode);
            if (!parsed.has_value()) {
                return invalid("scripting/export_mode", parsed.get_error().message());
            }
            settings.exportMode = parsed.value();
        }
        CONJURE_TRY(read_bool(section, "debug_symbols", settings.exportDebugSymbols));
        return core::result<void>::success();
    }

    /// <summary>
    /// "scheme://" and the generic, lexically normal form of the rest, or nullopt when the path has no scheme
    /// mount_table::split accepts. The rest alone is put in generic form: on POSIX the generic form of the whole text
    /// collapses the scheme's "//".
    /// </summary>
    [[nodiscard]] std::optional<std::string> scheme_qualified_text(const std::filesystem::path &path) {
        using split_result = std::pair<std::string_view, std::string_view>;
        const auto raw = path.u8string();
        const std::string given(raw.begin(), raw.end());
        const core::result<split_result> parts = core::vfs::mount_table::split(given);
        if (!parts.has_value()) {
            return std::nullopt;
        }
        const auto relative = project_path_from_text(parts.value().second);
        const std::string rest = project_path_text(relative.lexically_normal());
        return std::format("{}://{}", parts.value().first, rest);
    }

    /// <summary>
    /// Reads a document path of the "ui" section into 'target', the part after the scheme made lexically normal.
    /// Absent or empty is none. Anything else is "scheme://path" inside its mount whose file name is a stem and
    /// 'suffix', compared without case as importers match files; else PROJECT_INVALID naming 'pointer'. The file is
    /// not looked up: a document deleted since the last save leaves the project loadable.
    /// </summary>
    [[nodiscard]] core::result<void> read_ui_document_path(
      const value &section,
      std::string_view key,
      std::string_view pointer,
      std::string_view suffix,
      std::string_view kind,
      std::string &target
    ) {
        const value member = section[key];
        if (!member.is_valid()) {
            return core::result<void>::success();
        }
        if (!member.is_string()) {
            return invalid(pointer, "expected a string");
        }
        const std::string_view given = member.as_string();
        if (given.empty()) {
            target.clear();
            return core::result<void>::success();
        }
        std::optional<std::string> path = asset_path_text(given);
        const std::string_view name = path.has_value() ? core::vfs::path_utils::filename(*path) : std::string_view();
        if (name.size() <= suffix.size() || !core::str::iends_with(name, suffix)) {
            return invalid(
              pointer,
              std::format("'{}' names no {} (expected an asset path such as assets://ui/name{})", given, kind, suffix)
            );
        }
        target = std::move(*path);
        return core::result<void>::success();
    }

    /// <summary>
    /// Reads the UI registry, default and fallback fonts, scale, and text budgets (19 6.2, 11.3, 12.1.7, 12.1.8,
    /// and 12.8). As elsewhere, unknown members of "ui" or "ui.text" parse without warnings and to_json drops them.
    /// </summary>
    [[nodiscard]] core::result<void> read_ui(const value &root, ui_project_settings &settings) {
        CONJURE_TRY_ASSIGN(const value section, read_object(root, "ui"));
        if (!section.is_valid()) {
            return core::result<void>::success();
        }
        CONJURE_TRY(read_ui_document_path(
          section, "registry", "ui/registry", ui::UI_REGISTRY_EXTENSION, "UI registry", settings.registry
        ));
        CONJURE_TRY(read_ui_document_path(
          section, "default_font", "ui/default_font", text::FONT_DOCUMENT_EXTENSION, "font document",
          settings.defaultFont
        ));
        CONJURE_TRY(
          read_bool(section, "engine_font_fallback", settings.engineFontFallback, "ui/engine_font_fallback")
        );
        if (const value policy = section["scale_policy"]; policy.is_valid()) {
            if (!policy.is_string()) {
                return invalid("ui/scale_policy", "expected a string");
            }
            const core::result<ui::scale_policy> parsed = parse_scale_policy(policy.as_string());
            if (!parsed.has_value()) {
                return invalid("ui/scale_policy", parsed.get_error().message());
            }
            settings.scalePolicy = parsed.value();
        }
        if (const value reference = section["reference_size"]; reference.is_valid()) {
            const auto side_valid = [](const value &side) {
                return side.is_number() && side.as_f64() >= 1.0 && side.as_f64() <= MAX_OFFSCREEN_EXTENT;
            };
            if (!reference.is_array() || reference.size() != 2 || !side_valid(reference[0]) ||
                !side_valid(reference[1])) {
                return invalid(
                  "ui/reference_size",
                  std::format("expected a width and a height, each from 1 to {}", MAX_OFFSCREEN_EXTENT)
                );
            }
            settings.referenceSize = {reference[0].as_f32(), reference[1].as_f32()};
        }
        const value textSection = section["text"];
        if (!textSection.is_valid()) {
            return core::result<void>::success();
        }
        if (!textSection.is_object()) {
            return invalid("ui/text", "expected an object");
        }
        for (const ui_text_field &field : ui_text_fields()) {
            const std::string pointer = std::format("ui/text/{}", field.key);
            u32 &budget = settings.text.*field.member;
            CONJURE_TRY(read_u32(textSection, field.key, budget, pointer));
            if (budget < field.minimum || budget > field.maximum) {
                if (field.member == &ui_text_settings::dynamicPoolPages) {
                    return invalid(pointer, std::format("expected {} to {} pages", field.minimum, field.maximum));
                }
                return invalid(pointer, "expected at least one rasterisation per frame");
            }
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// A float as the JSON number project.json stores: the shortest decimal that reads back as the same f32,
    /// widened through text so 0.1f is written as 0.1 rather than 0.10000000149011612.
    /// </summary>
    [[nodiscard]] f64 number(f32 value) {
        const std::optional<f64> shortest = core::str::parse_double(std::format("{}", value));
        return shortest.value_or(static_cast<f64>(value));
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Free functions

std::string_view conjure::engine::to_string(ui::scale_policy value) noexcept {
    switch (value) {
        case ui::scale_policy::MATCH_MIN:
            return "match_min";
        case ui::scale_policy::MATCH_HEIGHT:
            return "match_height";
        case ui::scale_policy::PHYSICAL:
            return "physical";
    }
    return "match_min";
}

core::result<ui::scale_policy> conjure::engine::parse_scale_policy(std::string_view text) {
    for (const ui::scale_policy policy :
         {ui::scale_policy::MATCH_MIN, ui::scale_policy::MATCH_HEIGHT, ui::scale_policy::PHYSICAL}) {
        if (core::str::iequals(text, to_string(policy))) {
            return policy;
        }
    }
    return core::make_error(
      engine_error::BAD_ARGUMENTS,
      std::format("unknown scale policy '{}' (expected match_min, match_height, or physical)", text)
    );
}

std::string conjure::engine::detail::generic_path_text(const std::filesystem::path &path) {
    std::optional<std::string> qualified = scheme_qualified_text(path);
    if (qualified.has_value()) {
        return std::move(*qualified);
    }
    return project_path_text(path);
}

std::string conjure::engine::detail::startup_scene_asset_path(const std::filesystem::path &scene) {
    std::optional<std::string> qualified = scheme_qualified_text(scene);
    if (qualified.has_value()) {
        return std::move(*qualified);
    }
    std::string text = project_path_text(scene.lexically_normal());
    while (!text.empty() && text.front() == '/') {
        text.erase(text.begin());
    }
    return "assets://" + text;
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

std::string conjure::engine::game_file_stem(std::string_view name) {
    constexpr std::u32string_view UNSAFE = U"<>:\"/\\|?*";
    std::u32string clean = {};
    for (const char32_t letter : core::str::to_utf32(name)) {
        if (letter <= U' ' || (letter >= 127 && letter <= 159) || UNSAFE.find(letter) != UNSAFE.npos) {
            if (!clean.empty() && clean.back() != U' ') {
                clean += U' ';
            }
        } else {
            clean += letter;
        }
    }
    const std::string bytes = core::str::from_utf32(clean);
    std::string_view stem = core::str::trim(bytes, " .");
    // Keep the leaf short even with the suffix, and cut only at a code point boundary.
    if (stem.size() > 120) {
        usize end = 120;
        while ((static_cast<u8>(stem[end]) & 0xc0u) == 0x80u) {
            --end;
        }
        stem = core::str::trim(stem.substr(0, end), " .");
    }
    while (core::str::iends_with(stem, ".exe") || core::str::iends_with(stem, ".cnjr")) {
        stem = core::str::trim(stem.substr(0, stem.rfind('.')), " .");
    }
    if (stem.empty()) {
        return "Game";
    }
    // Windows also treats a device name followed by an extension as a device. Keep the same guards on Linux,
    // where the program has no suffix and could be named after one of the other files or folders in the export.
    const std::string lower = core::str::to_lower(stem);
    const std::string_view device = core::str::trim(stem.substr(0, stem.find('.')));
    const std::string first = core::str::to_lower(device);
    const std::string_view number = device.substr(std::min<usize>(3, device.size()));
    const bool port = (first.starts_with("com") || first.starts_with("lpt")) &&
      ((number.size() == 1 && number[0] >= '1' && number[0] <= '9') || number == "¹" || number == "²" || number == "³");
    const bool reserved = port || first == "con" || first == "prn" || first == "aux" || first == "nul"
      || first == "conin$" || first == "conout$" || lower == "conjure_runtime" || lower == PROJECT_FILE_NAME
      || lower == "cooked" || lower == "managed" || lower == "modules" || lower == "shaders"
      || lower == "third_party_notices.txt" || lower == "content_notices.txt"
      || (!lower.starts_with("game ") && (lower.ends_with(".dll") || lower.ends_with(".so")
        || lower.ends_with(".dylib")));
    if (reserved || stem.starts_with('-')) {
        // Keep the same length and extension rules after adding the prefix.
        return game_file_stem(std::format("Game {}", stem));
    }
    return std::string(stem);
}

project::project() {}

project::~project() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::span<const ui_text_field> conjure::engine::ui_text_fields() noexcept {
    static constexpr std::array<ui_text_field, 2> FIELDS = {{
      {"dynamic_pool_pages", &ui_text_settings::dynamicPoolPages, 1, text::GLYPH_POOL_MAX_PAGES,
       "How many pages can hold letters drawn while the game runs. Raise this when the Console asks for more pages."},
      {"rasterise_per_frame", &ui_text_settings::rasterisePerFrame, 1, std::numeric_limits<u32>::max(),
       "How many new letters can be drawn in a frame. Lower this to spread the work over more frames."},
    }};
    return FIELDS;
}

std::string conjure::engine::project_file_name(std::string_view name) {
    const bool portable =
      name.size() <= 255 - PROJECT_EXTENSION.size() && core::vfs::path_utils::is_portable_name(name);
    return std::format("{}{}", portable ? std::string(name) : game_file_stem(name), PROJECT_EXTENSION);
}

core::result<std::filesystem::path> project::locate(const std::filesystem::path &path) {
    using core::vfs::native_entry_kind;
    std::error_code error = {};
    auto requested = std::filesystem::absolute(path, error).lexically_normal();
    if (error || path.empty()) {
        return core::make_error(engine_error::PROJECT_NOT_FOUND, "cannot resolve '{}'", project_path_text(path));
    }
    if (!requested.has_filename() && requested.has_relative_path()) {
        requested = requested.parent_path();
    }
    const auto kind = core::vfs::native_kind_of(requested);
    if (!kind.has_value() && kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
        return kind.get_error();
    }
    // A link to a folder stands for that folder and keeps its own spelling. A link is never a project file itself.
    const bool directory = kind.has_value() && (kind.value() == native_entry_kind::DIRECTORY ||
      (kind.value() == native_entry_kind::LINK &&
       std::filesystem::is_directory(core::native_path(requested), error)));
    const auto name = project_path_text(requested.filename());
    const bool source = core::str::iends_with(name, PROJECT_EXTENSION);
    const bool legacy = name == PROJECT_FILE_NAME;
    const auto root = !directory && (source || legacy) ? requested.parent_path() : requested;
    // Even a missing file may be part of an interrupted replacement. Check before discovering alternatives.
    if (holds_interrupted_move(root)) {
        return core::make_error(
          engine_error::PROJECT_INVALID,
          "an export into '{}' was interrupted while it was moved into place; open the project it was exported from "
          "in the editor, or export it again, and the earlier game is put back",
          project_path_text(root)
        );
    }
    if (!kind.has_value()) {
        return core::make_error(engine_error::PROJECT_NOT_FOUND, "cannot find '{}'", project_path_text(requested));
    }
    if (!directory) {
        if (kind.value() != native_entry_kind::REGULAR_FILE || (!source && !legacy)) {
            return core::make_error(
              core::error_code::IO_FAILURE,
              "'{}' is not a directory or a regular project file", project_path_text(requested)
            );
        }
        if (source && name.size() == PROJECT_EXTENSION.size()) {
            return core::make_error(engine_error::PROJECT_INVALID, "a project file needs a name before .cnjr");
        }
        return requested;
    }

    CONJURE_TRY_ASSIGN(const auto entries, core::vfs::list_native_directory(root));
    std::vector<std::filesystem::path> projects = {};
    bool old = false;
    for (const auto &entry : entries) {
        const auto leaf = project_path_text(entry.path.filename());
        const bool json = leaf == PROJECT_FILE_NAME;
        if (!json && !core::str::iends_with(leaf, PROJECT_EXTENSION)) {
            continue;
        }
        if (entry.kind != native_entry_kind::REGULAR_FILE) {
            return core::make_error(
              core::error_code::IO_FAILURE, "not a regular project file: '{}'", project_path_text(entry.path)
            );
        }
        if (json) {
            old = true;
        } else if (leaf.size() == PROJECT_EXTENSION.size()) {
            return core::make_error(engine_error::PROJECT_INVALID, "a project file needs a name before .cnjr");
        } else {
            projects.push_back(entry.path);
        }
    }
    if (projects.size() > 1) {
        std::sort(projects.begin(), projects.end());
        std::string list = {};
        for (usize index = 0; index < projects.size(); ++index) {
            if (index != 0) {
                list += index + 1 < projects.size() ? ", " : projects.size() > 2 ? ", and " : " and ";
            }
            list += std::format("'{}'", project_path_text(projects[index].filename()));
        }
        return core::make_error(
          engine_error::PROJECT_INVALID, "This folder contains {}. Open one of these files instead of the folder.", list
        );
    }
    if (!projects.empty()) {
        return projects.front();
    }
    if (old) {
        return root / PROJECT_FILE_NAME;
    }
    return core::make_error(
      engine_error::PROJECT_NOT_FOUND, "no .cnjr project file in '{}'", project_path_text(root)
    );
}

core::result<project> project::load(const std::filesystem::path &path, project_parse_warnings warnings) {
    CONJURE_TRY_ASSIGN(const auto file, locate(path));
    const auto root = file.parent_path();
    const auto name = project_path_text(file.filename());
    core::vfs::native_file_system files(root, true);
    CONJURE_TRY_ASSIGN(const auto bytes, files.read_file(name));
    const std::string_view text(bytes.empty() ? "" : reinterpret_cast<const char *>(bytes.data()), bytes.size());
    project selected = {};
    selected.mRootDirectory = root;
    selected.mFileName = name;
    selected.mOpened = true;
    CONJURE_TRY_ASSIGN(auto loaded, selected.reparse(text, warnings));
    if (name == PROJECT_FILE_NAME && !loaded.description().cooked) {
        const auto proposed = project_file_name(loaded.game_name());
        return core::make_error(
          engine_error::PROJECT_INVALID,
          "Open '{}' in the editor to rename it, or rename it to '{}' before opening it.",
          project_path_text(file),
          project_path_text(root / std::filesystem::path(std::u8string(proposed.begin(), proposed.end())))
        );
    }
    if (name != PROJECT_FILE_NAME && warnings == project_parse_warnings::LOG) {
        const auto old = core::vfs::native_kind_of(root / PROJECT_FILE_NAME);
        if (old.has_value() && old.value() == core::vfs::native_entry_kind::REGULAR_FILE) {
            CONJURE_LOG_WARN(LOG_ENGINE, "Opened '{}'. The adjacent project.json was left alone.", name);
        }
    }
    return loaded;
}

core::result<std::string> project::read_icon(const core::json::value &given) {
    if (!given.is_valid()) {
        return std::string();
    }
    if (!given.is_string()) {
        return core::make_error(engine_error::PROJECT_INVALID, "icon: expected a string");
    }
    if (given.as_string().empty()) {
        return std::string();
    }
    std::optional<std::string> path = asset_path_text(given.as_string());
    if (!path.has_value()) {
        return core::make_error(
          engine_error::PROJECT_INVALID,
          "icon: '{}' is no asset path (expected one such as assets://textures/icon.png)",
          given.as_string()
        );
    }
    return std::move(*path);
}

core::result<project> project::reparse(std::string_view text, project_parse_warnings warnings) const {
    auto parsed = parse_named(text, mRootDirectory, warnings, mFileName);
    if (!parsed.has_value()) {
        const auto &error = parsed.get_error();
        if (!error.is_category<engine_error>()) {
            return error;
        }
        std::string_view message = error.message();
        if (message.starts_with("project.json ")) {
            message.remove_prefix(PROJECT_FILE_NAME.size() + 1);
        }
        return core::make_error(static_cast<engine_error>(error.code()), "{} {}", mFileName, message);
    }
    parsed.value().mFileName = mFileName;
    parsed.value().mOpened = mOpened;
    return parsed;
}

core::result<project> project::parse(
  std::string_view text,
  std::filesystem::path rootDirectory,
  project_parse_warnings warnings
) {
    return parse_named(text, std::move(rootDirectory), warnings, PROJECT_FILE_NAME);
}

core::result<project> project::parse_named(
  std::string_view text,
  std::filesystem::path rootDirectory,
  project_parse_warnings warnings,
  std::string_view fileName
) {
    const bool logWarnings = warnings == project_parse_warnings::LOG;
    core::result<core::json::document> parsed = core::json::document::parse(text);
    if (!parsed.has_value()) {
        return core::make_error(engine_error::PROJECT_PARSE_FAILED, parsed.get_error().message());
    }
    const core::json::document &document = parsed.value();
    const value root = document.root();
    if (!root.is_object()) {
        return invalid("/", "the root must be an object");
    }

    // A root given with a trailing separator ("C:/games/mygame/") has an empty filename(); drop it so the game
    // module and root_directory() are named after the folder. A bare root ("C:/", "/") stays as it is.
    if (!rootDirectory.has_filename() && rootDirectory.has_relative_path()) {
        rootDirectory = rootDirectory.parent_path();
    }
    project result = {};
    result.mRootDirectory = std::move(rootDirectory);
    project_description &description = result.mDescription;

    CONJURE_TRY(read_u32(root, "schema_version", description.schemaVersion));
    if (description.schemaVersion > PROJECT_SCHEMA_VERSION) {
        return core::make_error(
          engine_error::PROJECT_SCHEMA_TOO_NEW,
          std::format(
            "schema_version {} is newer than the supported {}",
            description.schemaVersion,
            PROJECT_SCHEMA_VERSION
          )
        );
    }
    CONJURE_TRY(read_string(root, "name", description.name));
    if (description.name.empty()) {
        return invalid("name", "a non-empty project name is required");
    }
    CONJURE_TRY(read_string(root, "version", description.version));
    CONJURE_TRY(read_string(root, "engine_version", description.engineVersion));
    CONJURE_TRY(read_path(root, "assets_root", description.assetsRoot));
    CONJURE_TRY(read_path(root, "cooked_root", description.cookedRoot));
    CONJURE_TRY(read_path(root, "startup_scene", description.startupScene));
    core::result<std::string> icon = read_icon(root[ICON_KEY]);
    if (icon.has_value()) {
        description.icon = std::move(icon).value();
    }
    CONJURE_TRY(read_bool(root, "cooked", description.cooked));
    result.mFileName = description.cooked ? std::string(PROJECT_FILE_NAME) : project_file_name(description.name);
    CONJURE_TRY(read_modules(root, description.modules));
    CONJURE_TRY(read_window(root, description.window));
    if (!root["window"].contains("title")) {
        description.window.title = result.game_name();
        result.mInheritedWindowTitle = description.window.title;
    }
    CONJURE_TRY(read_time(root, description.time));
    CONJURE_TRY(read_physics(root, description));
    CONJURE_TRY(read_rendering(root, description, warnings, fileName));
    CONJURE_TRY(read_audio(root, description.audio));
    if (root["audio"]["groups"].is_array()) {
        description.sourceGroups = core::json::document::from_value(root["audio"]["groups"]);
    }
    CONJURE_TRY(read_assets(root, description));
    CONJURE_TRY(read_scripting(root, description.scripting));
    CONJURE_TRY(read_ui(root, description.ui));
    CONJURE_TRY(read_strings(root, "layers", description.layers));
    if (description.layers.size() > 32) {
        return invalid("layers", "at most 32 layer names");
    }
    // Only an export lists runtime components (doc 19 12.1.15): a source project's list is ignored, with a WARN.
    if (description.cooked) {
        CONJURE_TRY(read_runtime_components(root, description.runtimeComponents));
    } else if (root["runtime_components"].is_valid() && logWarnings) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "{}: runtime_components is read only in an exported (cooked) project; ignored", fileName
        );
    }

    CONJURE_TRY_ASSIGN(const value extensions, read_object(root, "extensions"));
    description.extensions = core::json::document::object();
    if (extensions.is_valid()) {
        description.extensions = core::json::document::from_value(extensions);
    }

    // Unknown top-level keys: one WARN each, preserved inside extensions so save() keeps them (2.10).
    for (const core::json::member entry : root.members()) {
        if (entry.key == "extensions") {
            continue;
        }
        // A file may have had an "icon" of its own before the key meant anything here: one that is no asset path is
        // kept as any other unknown key is, and the project opens.
        const bool foreignIcon = entry.key == ICON_KEY && !icon.has_value();
        const bool known = std::find(KNOWN_KEYS.begin(), KNOWN_KEYS.end(), entry.key) != KNOWN_KEYS.end();
        if (known && !foreignIcon) {
            continue;
        }
        // The explicit extensions member is the canonical place (06 2.10): a stray top-level copy never replaces it.
        if (description.extensions.root()[entry.key].is_valid()) {
            if (logWarnings) {
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "{}: unknown key '{}' is also a member of extensions; the extensions member is kept",
                  fileName,
                  entry.key
                );
            }
            continue;
        }
        if (logWarnings && foreignIcon) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "{}: {}. It is preserved in extensions, and the project has Conjure's icon",
              fileName,
              icon.get_error().message()
            );
        } else if (logWarnings) {
            CONJURE_LOG_WARN(LOG_ENGINE, "{}: unknown key '{}' preserved in extensions", fileName, entry.key);
        }
        description.extensions.set(entry.key, entry.item);
    }
    return result;
}

core::result<void> project::save() const {
    if (mOpened) {
        const auto kind = core::vfs::native_kind_of(file_path());
        if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return core::make_error(
              core::error_code::IO_FAILURE, "Reopen the project. Its file '{}' is no longer available.", mFileName
            );
        }
    }
    const core::json::document document = to_json();
    return document.write_file(file_path(), true);
}

core::json::document project::to_json() const {
    const project_description &desc = mDescription;
    core::json::document root = core::json::document::object();
    root.set("schema_version", desc.schemaVersion);
    root.set("name", desc.name);
    root.set("version", desc.version);
    root.set("engine_version", desc.engineVersion.empty() ? std::string(engine_version_string()) : desc.engineVersion);
    root.set("assets_root", engine::detail::generic_path_text(desc.assetsRoot));
    root.set("cooked_root", engine::detail::generic_path_text(desc.cookedRoot));
    root.set("startup_scene", engine::detail::generic_path_text(desc.startupScene));
    if (!desc.icon.empty()) {
        root.set("icon", desc.icon);
    }
    root.set("cooked", desc.cooked);

    core::json::document modules = core::json::document::object();
    core::json::document searchPaths = core::json::document::array();
    for (const std::filesystem::path &path : desc.modules.searchPaths) {
        searchPaths.push_back(engine::detail::generic_path_text(path));
    }
    modules.set("search_paths", searchPaths);
    modules.set("engine_plugins", desc.modules.enginePlugins);
    core::json::document required = core::json::document::array();
    for (const std::string &name : desc.modules.required) {
        required.push_back(name);
    }
    modules.set("required", required);
    root.set("modules", modules);

    core::json::document window = core::json::document::object();
    if (!inherits_window_title()) {
        window.set("title", desc.window.title);
    }
    window.set("width", desc.window.width);
    window.set("height", desc.window.height);
    window.set("fullscreen", desc.window.fullscreen);
    window.set("resizable", desc.window.resizable);
    window.set("vsync", desc.window.vsync);
    window.set("aspect_ratio", to_string(desc.window.aspectRatio));
    root.set("window", window);

    core::json::document time = core::json::document::object();
    time.set("fixed_hz", std::round(1.0 / number(desc.time.fixedDeltaSeconds) * 1000.0) / 1000.0);
    time.set("max_frame_delta_seconds", number(desc.time.maxFrameDeltaSeconds));
    time.set("max_fixed_steps_per_frame", desc.time.maxFixedStepsPerFrame);
    time.set("time_scale", number(desc.time.timeScale));
    time.set("forced_frame_delta_seconds", number(desc.time.forcedFrameDeltaSeconds));
    time.set("interpolate_physics", desc.time.interpolatePhysics);
    root.set("time", time);

    // The raw physics section carries every key physics::physics_settings knows (R53); the engine's
    // summary fields are written over it so the two never disagree.
    core::json::document physics = desc.physicsSection;
    if (!physics.root().is_object()) {
        physics = core::json::document::object();
    }
    physics.set("enabled", desc.physics.enabled);
    core::json::document gravity = core::json::document::array();
    gravity.push_back(number(desc.physics.gravity.x));
    gravity.push_back(number(desc.physics.gravity.y));
    gravity.push_back(number(desc.physics.gravity.z));
    physics.set("gravity", gravity);
    physics.set("max_bodies", desc.physics.maxBodies);
    root.set("physics", physics);

    // The raw rendering section carries "defaults" and every key the engine does not read; the engine-owned keys
    // are written over it, so the two never disagree. A further engine-owned key is one more set() here. A legacy
    // anti-aliasing member a caller put back into the section is moved, dropped or kept as parse() does
    // (move_legacy_anti_aliasing), without the WARN.
    core::json::document rendering = desc.renderingSection;
    if (!rendering.root().is_object()) {
        rendering = core::json::document::object();
    }
    static_cast<void>(move_legacy_anti_aliasing(rendering));
    rendering.set("enabled", desc.rendering.enabled);
    rendering.set("backend", to_string(desc.rendering.backend));
    rendering.set("gpu_validation", to_string(desc.rendering.gpuValidation));
    root.set("rendering", rendering);

    core::json::document audio = core::json::document::object();
    audio.set("enabled", desc.audio.enabled);
    audio.set("backend", to_string(desc.audio.backend));
    audio.set("sample_rate", desc.audio.sampleRate);
    audio.set("device", desc.audio.deviceName);
    audio.set("master_gain", number(desc.audio.masterGain));
    audio.set("doppler_factor", number(desc.audio.dopplerFactor));
    audio.set("speed_of_sound", number(desc.audio.speedOfSound));
    core::json::document groups = core::json::document::array();
    for (const audio_group_setting &group : desc.audio.groups) {
        core::json::document item = core::json::document::object();
        item.set("name", group.name);
        item.set("parent", group.parent);
        item.set("gain", number(group.gain));
        groups.push_back(item);
    }
    audio.set("groups", groups);
    root.set("audio", audio);

    core::json::document assets = core::json::document::object();
    assets.set("hot_reload", desc.assets.hotReload);
    core::json::document alwaysInclude = core::json::document::array();
    for (const std::string &path : desc.alwaysInclude) {
        alwaysInclude.push_back(path);
    }
    assets.set("always_include", alwaysInclude);
    root.set("assets", assets);

    core::json::document scripting = core::json::document::object();
    scripting.set("enabled", desc.scripting.enabled);
    scripting.set("required", desc.scripting.required);
    scripting.set("assembly", engine::detail::generic_path_text(desc.scripting.gameAssembly));
    scripting.set("hot_reload", desc.scripting.hotReload);
    scripting.set("export_mode", to_string(desc.scripting.exportMode));
    scripting.set("debug_symbols", desc.scripting.exportDebugSymbols);
    root.set("scripting", scripting);

    core::json::document ui = core::json::document::object();
    ui.set("registry", desc.ui.registry);
    ui.set("default_font", desc.ui.defaultFont);
    ui.set("engine_font_fallback", desc.ui.engineFontFallback);
    ui.set("scale_policy", to_string(desc.ui.scalePolicy));
    ui.set("reference_size", core::json::array({number(desc.ui.referenceSize.x), number(desc.ui.referenceSize.y)}));
    core::json::document uiText = core::json::document::object();
    for (const ui_text_field &field : ui_text_fields()) {
        uiText.set(field.key, desc.ui.text.*field.member);
    }
    ui.set("text", uiText);
    root.set("ui", ui);

    core::json::document layers = core::json::document::array();
    for (const std::string &name : desc.layers) {
        layers.push_back(name);
    }
    root.set("layers", layers);

    if (desc.runtimeComponents.has_value()) {
        core::json::document components = core::json::document::array();
        for (const core::runtime_component_listing &listed : desc.runtimeComponents.value()) {
            core::json::document entry = core::json::document::object();
            entry.set("component", core::runtime_component_name(listed.component));
            entry.set("file", engine::detail::generic_path_text(listed.file));
            entry.set("identity", std::string_view(listed.identity));
            components.push_back(entry);
        }
        root.set("runtime_components", components);
    }

    if (desc.extensions.root().is_object()) {
        root.set("extensions", desc.extensions);
    } else {
        root.set("extensions", core::json::document::object());
    }
    return root;
}

std::filesystem::path project::file_path() const {
    return mRootDirectory / std::filesystem::path(std::u8string(mFileName.begin(), mFileName.end()));
}

std::filesystem::path project::assets_directory() const {
    if (mDescription.assetsRoot.is_absolute()) {
        return mDescription.assetsRoot.lexically_normal();
    }
    return (mRootDirectory / mDescription.assetsRoot).lexically_normal();
}

std::filesystem::path project::cooked_directory() const {
    if (mDescription.cookedRoot.is_absolute()) {
        return mDescription.cookedRoot.lexically_normal();
    }
    return (mRootDirectory / mDescription.cookedRoot).lexically_normal();
}

void project::apply_to(engine_config &config) const {
    const project_description &desc = mDescription;
    const bool headless = config.headless;

    config.modules = desc.modules;
    config.time = desc.time;
    config.physics = desc.physics;
    config.scripting.required = desc.scripting.required;
    config.scripting.gameAssembly = desc.scripting.gameAssembly;
    config.scripting.hotReload = desc.scripting.hotReload;
    config.scripting.exportMode = desc.scripting.exportMode;
    config.scripting.exportDebugSymbols = desc.scripting.exportDebugSymbols;
    config.audio.sampleRate = desc.audio.sampleRate;
    config.audio.deviceName = desc.audio.deviceName;
    config.audio.masterGain = desc.audio.masterGain;
    config.audio.dopplerFactor = desc.audio.dopplerFactor;
    config.audio.speedOfSound = desc.audio.speedOfSound;
    config.audio.groups = desc.audio.groups;
    config.audio.enabled = desc.audio.enabled;
    // The project only raises the level: to_json always writes the key, so most saved projects name OFF, and
    // reading that as a choice would switch off the debug layer a Debug build starts with. --gpu-validation,
    // applied after this merge (D9), sets any level for one run (code sweep F458).
    config.rendering.gpuValidation = std::max(desc.rendering.gpuValidation, config.rendering.gpuValidation);
    config.window.title = inherits_window_title() ? game_name() : desc.window.title;
    config.window.fullscreen = desc.window.fullscreen;
    config.window.resizable = desc.window.resizable;
    config.window.vsync = desc.window.vsync;
    config.window.aspectRatio = desc.window.aspectRatio;

    if (!headless) {
        // Headless keeps its null devices, its window size, its disabled scripting (--scripting turns it on
        // after this merge, D12) and its disabled asset hot reload (D8; the watcher's stat passes would run on
        // job threads during a headless frame).
        config.window.width = desc.window.width;
        config.window.height = desc.window.height;
        config.rendering.enabled = desc.rendering.enabled;
        config.rendering.backend = desc.rendering.backend;
        config.audio.backend = desc.audio.backend;
        config.assets.hotReload = desc.assets.hotReload;
        config.scripting.enabled = desc.scripting.enabled;
    } else {
        // A headless time setting keeps its forced delta: the project's wall-clock preference is for
        // interactive runs. It stays within the project's frame clamp, which validate() requires and which
        // would have shortened it to the same value anyway.
        const engine_config headlessDefaults = engine_config::headless_defaults();
        config.time.forcedFrameDeltaSeconds =
          std::min(headlessDefaults.time.forcedFrameDeltaSeconds, config.time.maxFrameDeltaSeconds);
    }

    if (config.startupSceneOverride.empty() && !desc.startupScene.empty()) {
        config.startupSceneOverride = desc.startupScene;
    }
}

std::vector<startup_problem> project::startup_problems() const {
    std::vector<startup_problem> problems = {};
    engine_config config = engine_config::defaults();
    apply_to(config);

    const core::result<void> configured = config.validate();
    if (!configured.has_value()) {
        problems.push_back({
          startup_check::CONFIGURATION,
          std::format("the project would not open: {}", configured.get_error().message())
        });
    }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    if (config.physics.enabled) {
        const core::result<physics::physics_settings> simulated =
          physics_subsystem::make_physics_settings(config, this);
        if (!simulated.has_value()) {
            problems.push_back({
              startup_check::PHYSICS,
              std::format("the project would not open: {}", simulated.get_error().message())
            });
        }
    }
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    if (config.audio.enabled) {
        const core::result<void> audible = audio_subsystem::make_audio_settings(config, nullptr).validate();
        if (!audible.has_value()) {
            problems.push_back({
              startup_check::AUDIO,
              std::format("the game would have no sound: {}", audible.get_error().message())
            });
        }
    }
#endif
    return problems;
}

std::vector<project_module_entry> project::module_manifests() const {
    std::vector<project_module_entry> entries = {};
    std::error_code ignored = {};

    const std::filesystem::path gameManifest = mRootDirectory / "module.json";
    if (std::filesystem::is_regular_file(core::native_path(gameManifest), ignored)) {
        project_module_entry entry = {};
        entry.name = project_path_text(mRootDirectory.filename());
        entry.manifestPath = gameManifest;
        entry.required = true;
        entries.push_back(std::move(entry));
    }

    for (const std::filesystem::path &searchPath : mDescription.modules.searchPaths) {
        const std::filesystem::path directory =
          searchPath.is_absolute() ? searchPath : (mRootDirectory / searchPath).lexically_normal();
        if (!std::filesystem::is_directory(core::native_path(directory), ignored)) {
            continue;
        }
        // An explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3), so an
        // unreadable entry would throw out of a function that returns no error.
        std::vector<std::filesystem::path> children = {};
        std::filesystem::directory_iterator walker(core::native_walk_root(directory), ignored);
        const std::filesystem::directory_iterator end = {};
        while (walker != end) {
            std::error_code status = {};
            if (walker->is_directory(status)) {
                children.push_back(directory / walker->path().filename());
            }
            walker.increment(ignored);
            if (ignored) {
                break;
            }
        }
        std::sort(children.begin(), children.end());
        for (const std::filesystem::path &child : children) {
            const std::filesystem::path manifest = child / "module.json";
            if (!std::filesystem::is_regular_file(core::native_path(manifest), ignored)) {
                continue;
            }
            project_module_entry entry = {};
            entry.name = project_path_text(child.filename());
            entry.manifestPath = manifest;
            const std::vector<std::string> &required = mDescription.modules.required;
            entry.required = std::find(required.begin(), required.end(), entry.name) != required.end();
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}
