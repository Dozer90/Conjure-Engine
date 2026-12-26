#pragma once

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace conjure::editor {

    /// <summary>
    /// Reads the facts for this exact payload on a worker. Keep a single file open from the header through the
    /// importer's read, so a cache replacement cannot pair one import's header with another import's contents.
    /// </summary>
    [[nodiscard]] inline core::result<std::vector<assets::import_fact>> read_import_facts(
      const assets::asset_cache &cache,
      const assets::cooked_fact_reader &reader,
      const assets::asset_id &id,
      u64 payloadHash
    ) {
        // A full job queue can run even a LOW job inline on the caller.
        if (core::jobs::is_main_thread()) {
            return core::make_error(core::error_code::INVALID_STATE, "cooked facts need a worker");
        }
        if (!reader || payloadHash == 0) {
            return core::make_error(core::error_code::NOT_FOUND, "no cooked facts for this import");
        }
        CONJURE_TRY_ASSIGN(auto file, cache.vfs().open_read(cache.blob_path(id)));
        std::array<std::byte, assets::cooked_blob_header::SIZE> bytes = {};
        CONJURE_TRY_ASSIGN(const auto count, file->read_at(0, bytes));
        CONJURE_TRY_ASSIGN(const auto header, assets::parse_cooked_blob_header(std::span(bytes).first(count)));
        const auto offset = header.payload_offset();
        if (header.id != id || header.payloadHash != payloadHash || offset > file->size() ||
          header.payloadSize != file->size() - offset) {
            return core::make_error(core::error_code::NOT_FOUND, "the cooked file has changed");
        }
        return reader(*file, offset, header.payloadSize);
    }
}
