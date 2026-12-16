#pragma once

// The UI fixture the UI benchmarks share: the HUD of tests/ui/data (CONJURE_BENCH_UI_HUD_FILE), imported and loaded
// through the UI module's importer and loader as the engine cooks it.

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_payload.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"

#include <cstddef>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::bench::support {

    /// <summary>
    /// The HUD fixture imported and loaded through the UI module's importer and loader, as the engine cooks it;
    /// 'failure' names the step that failed.
    /// </summary>
    [[nodiscard]] inline std::optional<ui::ui_document> load_ui_hud_fixture(std::string &failure) {
        std::ifstream file(CONJURE_BENCH_UI_HUD_FILE, std::ios::binary);
        if (!file.good()) {
            failure = "missing UI fixture " + std::string(CONJURE_BENCH_UI_HUD_FILE);
            return std::nullopt;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::vector<std::byte> bytes(text.size());
        for (usize index = 0; index < text.size(); ++index) {
            bytes[index] = static_cast<std::byte>(text[index]);
        }

        core::vfs::memory_file_system fileSystem = {};
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        if (!ui::register_asset_types(types, importers).has_value()) {
            failure = "the UI asset types did not register";
            return std::nullopt;
        }
        const assets::asset_importer *importer = importers.find_for_path("ui/gameplay_hud.ui.json");
        if (importer == nullptr) {
            failure = "no importer for .ui.json";
            return std::nullopt;
        }
        // The HUD names its images and font by path; any id resolves them, as nothing here loads them.
        const core::uuid hudId(0x1001, 1);
        assets::sub_asset_table subAssets = {};
        assets::import_context context(
          fileSystem,
          "assets://ui/gameplay_hud.ui.json",
          "assets/ui/gameplay_hud.ui.json",
          bytes,
          {},
          "windows",
          hudId,
          subAssets,
          [](std::string_view assetPath) -> std::optional<assets::asset_id> {
              return core::uuid(0x1001, static_cast<u64>(std::hash<std::string_view>{}(assetPath) | 1u));
          }
        );
        core::result<assets::import_output> imported = importer->import(context);
        if (!imported.has_value() || imported.value().assets.size() != 1) {
            failure = "the HUD fixture did not import";
            return std::nullopt;
        }

        const assets::asset_loader *loader = types.find_loader(assets::asset_type_traits<ui::ui_document>::id());
        if (loader == nullptr) {
            failure = "no loader for ui_document";
            return std::nullopt;
        }
        assets::load_context load = {};
        load.id = hudId;
        load.type = loader->type();
        core::result<assets::asset_payload> loaded = loader->load_cpu(load, imported.value().assets[0].payload);
        if (!loaded.has_value()) {
            failure = "the HUD fixture did not load";
            return std::nullopt;
        }
        core::result<assets::asset_payload> finalised = loader->finalise({}, std::move(loaded).value());
        if (!finalised.has_value()) {
            failure = "the HUD fixture did not finalise";
            return std::nullopt;
        }
        const ui::ui_document *document = assets::payload_as<ui::ui_document>(finalised.value());
        if (document == nullptr) {
            failure = "the HUD fixture's payload is not a ui_document";
            return std::nullopt;
        }
        return *document;
    }
}
