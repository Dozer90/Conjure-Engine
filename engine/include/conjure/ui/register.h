#pragma once

#include "conjure/ui/ui_registry.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>
#include <vector>

// What the UI module registers with the asset system (docs/design/19_ui_system.md 18.5, 24.1).
//
//   CONJURE_TRY(ui::register_asset_types(types, importers));                       // engine start-up, main thread
//
// Two types are cooked only when an export reaches them (COOK_WHEN_REFERENCED): UI documents (.ui.json, see
// ui_document.h) and the project's UI registry (.uiregistry.json), whose cooked form names each registration's
// document by asset id and depends on every one of them, so cooking the registry cooks the documents it lists.
// Neither type has a fallback: a document that fails to load creates no instance.
//
// And one source no pack holds (EXCLUDE_FROM_PACK): the contracts manifest (.contracts.json) that the editor writes
// beside the C# it makes of the documents. Only the editor reads the file; an import keeps its hash and looks at
// nothing else.

namespace conjure::assets {
    class asset_type_registry;
    class importer_registry;
}

namespace conjure::ui {

    /// <summary>
    /// The asset types the module registers.
    /// </summary>
    inline constexpr std::string_view UI_DOCUMENT_TYPE_NAME = "conjure.ui.document";
    inline constexpr std::string_view UI_REGISTRY_TYPE_NAME = "conjure.ui.registry";
    inline constexpr std::string_view UI_CONTRACTS_TYPE_NAME = "conjure.ui.contracts_manifest";

    /// <summary>
    /// The importers' ids: .ui.json documents, .uiregistry.json registries and .contracts.json manifests.
    /// </summary>
    inline constexpr std::string_view UI_DOCUMENT_IMPORTER_ID = "conjure.ui.document_importer";
    inline constexpr std::string_view UI_REGISTRY_IMPORTER_ID = "conjure.ui.registry_importer";
    inline constexpr std::string_view UI_CONTRACTS_IMPORTER_ID = "conjure.ui.contracts_manifest_importer";

    /// <summary>
    /// The registry file's extension, and the contracts manifest's.
    /// </summary>
    inline constexpr std::string_view UI_REGISTRY_EXTENSION = ".uiregistry.json";
    inline constexpr std::string_view UI_CONTRACTS_EXTENSION = ".contracts.json";

    /// <summary>
    /// One registration of a loaded registry: its name, its document and when it is created.
    /// </summary>
    struct registry_instance {
        std::string name = {};
        assets::asset_id document = {};
        registry_create create = registry_create::STARTUP;

        [[nodiscard]] bool operator==(const registry_instance &) const = default;
    };

    /// <summary>
    /// A loaded UI registry: its registrations in file order, each document resolved to its asset id.
    /// </summary>
    struct CONJURE_API registry_asset {
        std::vector<registry_instance> instances = {};
        std::string startScreen = {};    // Registration name of the initial base screen. Empty starts hidden.

        /// <summary>
        /// The registration of that name, or nullptr.
        /// </summary>
        [[nodiscard]] const registry_instance *find(std::string_view name) const noexcept;
    };

    /// <summary>
    /// Registers the three types and their importers. Main thread, from the UI subsystem's startup. Errors are those of
    /// the two registries (TYPE_DUPLICATE, ALREADY_EXISTS, ...).
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> register_asset_types(
      assets::asset_type_registry &types,
      assets::importer_registry &importers
    );
}

CONJURE_DECLARE_ASSET_TYPE(conjure::ui::registry_asset, "conjure.ui.registry");
