#pragma once

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"

#include <string>
#include <string_view>

namespace conjure::editor::support {

    /// Snapshot of the path and both byte streams as shown at the start of a material gesture.
    [[nodiscard]] core::json::document material_guard(
      std::string_view path,
      std::string_view source,
      std::string_view meta
    );

    /// Refuse stale targets and a redirected or read-only file before writing the gesture.
    [[nodiscard]] core::result<void> check_material_target(
      assets::asset_database &database,
      const assets::asset_id &id,
      std::string_view file,
      const core::json::value &args
    );

    /// Edit one exposed member of an already parsed document, retaining all other source bytes.
    [[nodiscard]] core::result<std::string> edit_material(
      const assets::asset_database &database,
      const core::json::value &root,
      std::string_view source,
      const core::json::value &args
    );
}
