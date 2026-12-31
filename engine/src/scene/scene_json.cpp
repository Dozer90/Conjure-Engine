#include "scene/scene_json.h"

#include "conjure/scene/components.h"
#include "conjure/scene/scene_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/json/document.h"

#include <array>
#include <format>
#include <numbers>
#include <string>
#include <utility>

using namespace conjure;
using namespace conjure::scene;

namespace {

    /// <summary>
    /// A component field renamed since files were written: an old file's value under oldName is multiplied
    /// by scale and stored under newName. The names hold no '/' or '~', so they need no JSON Pointer escaping.
    /// </summary>
    struct renamed_field {
        std::string_view component;
        std::string_view oldName;
        std::string_view newName;
        f64 scale = 1.0;
    };

    // Code sweep F628: the slope limit is stored in radians like every other authored angle.
    constexpr std::array<renamed_field, 1> RENAMED_FIELDS = {
        renamed_field{
          "conjure.physics.character_controller",
          "maxSlopeAngleDegrees",
          "maxSlopeAngleRadians",
          std::numbers::pi_v<f64> / 180.0
        },
    };

    [[nodiscard]] bool needs_migration(const core::json::value &component, const renamed_field &field) noexcept {
        return component.is_object() && component.contains(field.oldName) && !component.contains(field.newName);
    }
}

core::result<detail::file_header> conjure::scene::detail::read_header(
  const core::json::value &in,
  std::string_view expectedFormat
) {
    if (!in.is_object()) {
        return core::make_error(scene_error::BAD_FORMAT, "the file root must be an object");
    }
    const core::json::value format = in["format"];
    if (!format.is_string()) {
        return core::make_error(scene_error::BAD_FORMAT, "the header has no \"format\" string");
    }
    if (format.as_string() != expectedFormat) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "the header format is \"{}\", expected \"{}\"",
          format.as_string(),
          expectedFormat
        );
    }
    const core::json::value version = in["version"];
    if (!version.is_number() || !version.is_integer()) {
        return core::make_error(scene_error::BAD_FORMAT, "the header has no integer \"version\"");
    }
    const u64 declared = version.as_u64(0xFFFFFFFFFFFFFFFFull);
    if (declared > SCENE_FORMAT_VERSION) {
        return core::make_error(
          scene_error::UNSUPPORTED_VERSION,
          "the file is version {}, this build reads up to {}",
          declared,
          SCENE_FORMAT_VERSION
        );
    }
    if (declared == 0) {
        return core::make_error(scene_error::BAD_FORMAT, "the header version must be at least 1");
    }

    file_header header = {};
    header.version = static_cast<u32>(declared);
    const core::json::value name = in["name"];
    if (name.is_valid() && !name.is_string() && !name.is_null()) {
        return core::make_error(scene_error::BAD_FORMAT, "the header \"name\" must be a string");
    }
    header.name = std::string(name.as_string());
    return header;
}

void conjure::scene::detail::write_header(core::json::writer &out, std::string_view format, std::string_view name) {
    out.key("format");
    out.value(format);
    out.key("version");
    out.value(SCENE_FORMAT_VERSION);
    out.key("name");
    out.value(name);
}

std::optional<core::json::document> conjure::scene::detail::migrate_renamed_fields(
  const core::json::value &archive
) {
    std::optional<core::json::document> migrated = std::nullopt;
    usize entityIndex = 0;
    for (const core::json::value entity : archive["entities"]) {
        const core::json::value components = entity["components"];
        for (const renamed_field &field : RENAMED_FIELDS) {
            const core::json::value component = components[field.component];
            if (!needs_migration(component, field)) {
                continue;
            }
            core::json::document updated = core::json::document::from_value(component);
            const core::json::value old = component[field.oldName];
            if (old.is_number()) {
                updated.set(field.newName, old.as_f64() * field.scale);
            } else {
                updated.set(field.newName, old);
            }
            updated.erase(field.oldName);
            if (!migrated.has_value()) {
                migrated = core::json::document::from_value(archive);
            }
            const std::string pointer = std::format("/entities/{}/components/{}", entityIndex, field.component);
            CONJURE_VERIFY(migrated->set_pointer(pointer, updated), "could not migrate '{}'", pointer);
        }
        // Old listeners stored their switch in the value. Keep an explicit off tag even in a mixed file.
        constexpr std::string_view LISTENER = "conjure.audio.audio_listener";
        const core::json::value active = components[LISTENER]["active"];
        if (active.is_bool()) {
            if (!migrated.has_value()) {
                migrated = core::json::document::from_value(archive);
            }
            core::json::document listener = core::json::document::from_value(components[LISTENER]);
            listener.erase("active");
            const std::string pointer = std::format("/entities/{}/components/{}", entityIndex, LISTENER);
            CONJURE_VERIFY(migrated->set_pointer(pointer, listener), "could not migrate '{}'", pointer);
            if (!active.as_bool() && !components.contains("conjure.audio.audio_listener:off")) {
                CONJURE_VERIFY(migrated->set_pointer(pointer + ":off", core::json::document::object()),
                  "could not switch off '{}'", pointer);
            }
        }
        ++entityIndex;
    }
    return migrated;
}

core::result<std::optional<prefab_file>> conjure::scene::detail::read_nested_text(
  const core::json::value &in,
  prefab_file_kind kind,
  std::string_view fileName
) {
    const core::result<u32> version = read_file_version(in);
    if (!version.has_value()) {
        // A file from a newer build is said here, with the version this build reads up to. Every other mistake is
        // left to the reader of the older format, whose messages name the place.
        if (version.get_error().is(scene_error::UNSUPPORTED_VERSION)) {
            return version.get_error();
        }
        return std::optional<prefab_file>();
    }
    if (version.value() != NESTED_FORMAT_VERSION) {
        return std::optional<prefab_file>();
    }
    CONJURE_TRY_ASSIGN(prefab_file file, read_prefab_file(in, fileName));
    if (file.kind != kind) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}' is a {}, expected a {}",
          fileName,
          file.kind == prefab_file_kind::SCENE ? "scene" : "prefab",
          kind == prefab_file_kind::SCENE ? "scene" : "prefab"
        );
    }
    return std::optional<prefab_file>(std::move(file));
}

std::string conjure::scene::detail::canonical_settings(const core::json::document &settings) {
    if (!settings.root().is_object()) {
        return "{}";
    }
    return settings.to_canonical_string();
}
