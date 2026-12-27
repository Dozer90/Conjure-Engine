#pragma once

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

// Reading an asset's cooked file from a job (#183, #383): what the Assets panel shows of an asset beside its record (a
// texture's picture, whether a clip is streamed) lies in that file, and no job may use the engine's own file system,
// which an engine restart replaces. A job takes a cooked_place by value and opens the files itself, read-only.
// Private to conjure_editor_ui.

namespace conjure::editor::ui {

    /// <summary>
    /// Where a project's cooked files lie on the disk.
    /// </summary>
    struct cooked_place {
        std::filesystem::path root = {};        // of the database's file system
        std::string cacheRoot = "";             // under it, without the platform's folder
        std::string platform = "";
    };

    /// <summary>
    /// The place of a database's cache; nullopt for one that is not on the disk (a session without a project keeps its
    /// cache in memory).
    /// </summary>
    [[nodiscard]] std::optional<cooked_place> cooked_place_of(const assets::asset_cache &cache);

    /// <summary>
    /// An open cooked file and where its payload lies in it.
    /// </summary>
    struct cooked_file {
        std::unique_ptr<core::vfs::file> file = nullptr;
        u64 payloadOffset = 0;
        u64 payloadSize = 0;
        assets::asset_type_id type = assets::asset_type_id::INVALID;
    };

    /// <summary>
    /// Opens the cooked file of 'id'. Any thread. NOT_FOUND while the file is not the one of the import 'payloadHash'
    /// names, and the errors of asset_cache::read_header.
    /// </summary>
    [[nodiscard]] core::result<cooked_file> open_cooked_file(
      const cooked_place &place,
      const assets::asset_id &id,
      u64 payloadHash
    );
}
