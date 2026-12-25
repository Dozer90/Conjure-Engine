#include "conjure/ui/register.h"
#include "ui_assets.h"

#include "model/program.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/error.h"

#include <memory>
#include <string>
#include <utility>

namespace conjure::ui {

    const registry_instance *registry_asset::find(std::string_view name) const noexcept {
        for (const registry_instance &instance : instances) {
            if (instance.name == name) {
                return &instance;
            }
        }
        return nullptr;
    }

    core::result<void> register_asset_types(assets::asset_type_registry &types, assets::importer_registry &importers) {
        CONJURE_TRY(types.register_type(
          assets::make_asset_type_desc<ui_document>(
            std::make_unique<detail::ui_document_loader>(),
            detail::PROGRAM_VERSION,
            assets::asset_type_flags::COOK_WHEN_REFERENCED
          )
        ));
        CONJURE_TRY(types.register_type(
          assets::make_asset_type_desc<registry_asset>(
            std::make_unique<detail::ui_registry_loader>(),
            detail::UI_REGISTRY_COOKED_VERSION,
            assets::asset_type_flags::COOK_WHEN_REFERENCED
          )
        ));
        assets::asset_type_desc contracts = {};
        contracts.id = assets::make_asset_type_id(UI_CONTRACTS_TYPE_NAME);
        contracts.name = std::string(UI_CONTRACTS_TYPE_NAME);
        contracts.flags = assets::asset_type_flags::EXCLUDE_FROM_PACK;
        CONJURE_TRY(types.register_type(std::move(contracts)));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::ui_document_importer>()));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::ui_registry_importer>()));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::ui_contracts_importer>()));
        return core::status::success();
    }
}
