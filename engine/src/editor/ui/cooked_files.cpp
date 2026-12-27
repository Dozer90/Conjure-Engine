#include "editor/ui/cooked_files.h"

#include "conjure/core/error.h"
#include "conjure/core/vfs/native_file_system.h"

#include <string_view>

namespace conjure::editor::ui {

    std::optional<cooked_place> cooked_place_of(const assets::asset_cache &cache) {
        const auto *native = dynamic_cast<const core::vfs::native_file_system *>(&cache.vfs());
        const std::string_view platform = cache.platform();
        std::string_view root = cache.root();
        if (native == nullptr || root.size() <= platform.size() + 1 || !root.ends_with(platform)) {
            return std::nullopt;
        }
        root.remove_suffix(platform.size() + 1);
        return cooked_place{native->root(), std::string(root), std::string(platform)};
    }

    core::result<cooked_file> open_cooked_file(
      const cooked_place &place,
      const assets::asset_id &id,
      u64 payloadHash
    ) {
        core::vfs::native_file_system files(place.root, true);
        const assets::asset_cache cache(files, place.cacheRoot, place.platform);
        assets::cooked_blob_header header = {};
        CONJURE_TRY_ASSIGN(header, cache.read_header(id));
        if (header.payloadHash != payloadHash) {
            return core::make_error(core::error_code::NOT_FOUND, "the cooked file is another import's");
        }
        cooked_file opened = {
          .payloadOffset = header.payload_offset(), .payloadSize = header.payloadSize, .type = header.type,
        };
        CONJURE_TRY_ASSIGN(opened.file, files.open_read(cache.blob_path(id)));
        return opened;
    }
}
