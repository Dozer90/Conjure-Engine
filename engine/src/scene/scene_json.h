#pragma once

#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"

#include <optional>
#include <string>
#include <string_view>

// The file headers shared by scene_serializer, the importers and the loaders (docs/design/13_scene.md
// 2.3, 2.4): validation of format and version, the key order of the writers, the canonical form of
// the settings document and the migration of component fields renamed since a file was written.

namespace conjure::scene::detail {

    /// <summary>
    /// Header fields common to both formats.
    /// </summary>
    struct file_header {
        std::string name = {};
        u32 version = 0;
    };

    /// <summary>
    /// Checks the root object, "format" and "version" (BAD_FORMAT, UNSUPPORTED_VERSION) and reads the
    /// name; a missing name is empty.
    /// </summary>
    [[nodiscard]] core::result<file_header> read_header(const core::json::value &in, std::string_view expectedFormat);

    /// <summary>
    /// Writes the leading header members format, version and name.
    /// </summary>
    void write_header(core::json::writer &out, std::string_view format, std::string_view name);

    /// <summary>
    /// A copy of an "archive" object in which every component field renamed since the file was written is
    /// moved to its current name, or nullopt when the archive holds none (the common case, which copies
    /// nothing). Today one field: conjure.physics.character_controller's maxSlopeAngleDegrees becomes
    /// maxSlopeAngleRadians, its number converted from degrees. A value that is not a number ("inf", "-inf",
    /// null: what the archive writes for a non-finite float) is moved unchanged, so the component reader
    /// judges it under the current name. A component that already has the current name keeps it and ignores
    /// the old one. Works on the JSON whatever the header version, before the archive is read.
    /// </summary>
    [[nodiscard]] std::optional<core::json::document> migrate_renamed_fields(const core::json::value &archive);

    /// <summary>
    /// Sets every rotation that cannot be stored (storable_rotation) to none, with a WARN that names the object, at
    /// most ten per file. 'kind' and 'documentName' are only used in the message. A file of either version goes
    /// through it: a version 2 file once it is joined.
    /// </summary>
    void repair_rotations(
      ecs::entity_archive &archive,
      const scene_component_ids &ids,
      std::string_view kind,
      std::string_view documentName
    );

    /// <summary>
    /// The text of a file that holds prefabs (version 2), read but not joined, or nullopt for a text that is not
    /// version 2: the caller reads that one as before, and gets that reader's errors. BAD_FORMAT for a version 2
    /// text of the other kind, and whatever read_prefab_file refuses. 'fileName' is only used in messages.
    /// </summary>
    [[nodiscard]] core::result<std::optional<prefab_file>> read_nested_text(
      const core::json::value &in,
      prefab_file_kind kind,
      std::string_view fileName
    );

    /// <summary>
    /// The canonical text of a settings document; "{}" for a document whose root is not an object.
    /// </summary>
    [[nodiscard]] std::string canonical_settings(const core::json::document &settings);
}
