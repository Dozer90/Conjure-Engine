#include "font_importers.h"

#include "conjure/text/font_document.h"
#include "conjure/text/register.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <string>
#include <string_view>
#include <utility>

// The licence text's importer (font_importers.h; docs/design/19_ui_system.md 12.1.10). A licence text sits beside the
// fonts it covers and is read by their documents as a side file; as its own record it is checked to be UTF-8 and kept
// as it is, never packed. It claims no extension, so only a .meta that names it reaches it.

namespace conjure::text::detail {

    std::string_view font_licence_importer::id() const noexcept {
        return FONT_LICENCE_IMPORTER_ID;
    }

    u32 font_licence_importer::version() const noexcept {
        return FONT_LICENCE_IMPORTER_VERSION;
    }

    std::span<const std::string_view> font_licence_importer::extensions() const noexcept {
        return {};
    }

    core::result<assets::import_output> font_licence_importer::import(assets::import_context &context) const {
        const std::span<const std::byte> bytes = context.source_bytes();
        const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!core::str::is_valid_utf8(text)) {
            return core::make_error(
              font_error::FONT_LICENCE_INVALID,
              "{}: the licence text is not UTF-8",
              context.source_path()
            );
        }

        assets::imported_asset primary = {};
        primary.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
        primary.type = assets::make_asset_type_id(FONT_LICENCE_TYPE_NAME);
        primary.payload.assign(bytes.begin(), bytes.end());

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }
}
