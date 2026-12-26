#pragma once

#include "conjure/core/json/document.h"

#include <string_view>

namespace conjure::assets {
    class asset_importer;
}

namespace conjure::editor {

    /// <summary>
    /// The built-in help for an importer's setting, its disabled state and a cooked fact, respectively.
    /// </summary>
    [[nodiscard]] std::string_view import_setting_help(std::string_view importer, std::string_view key) noexcept;
    [[nodiscard]] std::string_view import_disabled_help(std::string_view importer, std::string_view key) noexcept;
    [[nodiscard]] std::string_view import_fact_help(std::string_view importer, std::string_view key) noexcept;

    /// <summary>
    /// The settings shared by Properties and asset.importers. A module's own text fills gaps in the editor table.
    /// </summary>
    [[nodiscard]] core::json::document describe_import_settings(const assets::asset_importer &importer);
}
