#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_payload.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Shared by the UI tests that import documents: the fixtures in tests/ui/data, a memory file system, the UI module's
// types and importers registered as the engine registers them, the project's asset paths, and an import and a load
// through them (register.h).

namespace conjure::ui::testing {

    /// <summary>
    /// The asset ids the fixtures' paths resolve to.
    /// </summary>
    inline const core::uuid HUD_ID = core::uuid(0x1001, 1);
    inline const core::uuid BAR_ID = core::uuid(0x1001, 2);
    inline const core::uuid PORTRAIT_ID = core::uuid(0x1001, 3);
    inline const core::uuid FONT_ID = core::uuid(0x1001, 4);
    inline const core::uuid IMPORTED_ID = core::uuid(7, 7);

    [[nodiscard]] inline std::vector<std::byte> bytes_of(std::string_view text) {
        std::vector<std::byte> bytes = {};
        bytes.reserve(text.size());
        for (const char character : text) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        return bytes;
    }

    /// <summary>
    /// A file of tests/ui/data ("gameplay_hud.ui.json", "forbidden/node_clip.ui.json").
    /// </summary>
    [[nodiscard]] inline std::string read_fixture(std::string_view relativePath) {
        const std::string path = std::string(CONJURE_UI_TEST_DATA_DIR) + "/" + std::string(relativePath);
        std::ifstream file(path, std::ios::binary);
        REQUIRE_MESSAGE(file.good(), "missing fixture " << path);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// The registries with the UI module's types and importers, over a memory file system, and the project's asset
    /// paths: the HUD, its images and its font.
    /// </summary>
    class ui_import_fixture {
        public:
            core::vfs::memory_file_system fileSystem = {};
            assets::asset_type_registry types = {};
            assets::importer_registry importers = {};
            std::vector<std::pair<std::string, core::uuid>> paths = {
              {"assets://ui/gameplay_hud.ui.json", HUD_ID},
              {"assets://ui/bar.png", BAR_ID},
              {"assets://ui/portrait.png", PORTRAIT_ID},
              {"assets://fonts/ui.font.json", FONT_ID},
            };
            std::vector<std::string> warnings = {};     // the import report's, of the last import
            std::vector<std::string> sideFiles = {};    // what the last import read beside its source

        public:
            ui_import_fixture() {
                const core::result<void> registered = register_asset_types(types, importers);
                REQUIRE(registered.has_value());
            }

        public:
            void write(std::string_view relativePath, std::string_view text) {
                const std::string filePath = std::string("assets/") + std::string(relativePath);
                REQUIRE(fileSystem.write_file(filePath, bytes_of(text)).has_value());
            }

            /// <summary>
            /// Imports "assets/&lt;relativePath&gt;" with the importer its extension selects.
            /// </summary>
            [[nodiscard]] core::result<assets::import_output> import(std::string_view relativePath) {
                const assets::asset_importer *importer = importers.find_for_path(relativePath);
                REQUIRE(importer != nullptr);
                const std::string filePath = std::string("assets/") + std::string(relativePath);
                core::result<std::vector<std::byte>> bytes = fileSystem.read_file(filePath);
                REQUIRE(bytes.has_value());
                assets::sub_asset_table subAssets = {};
                const std::vector<std::pair<std::string, core::uuid>> known = paths;
                assets::import_context context(
                  fileSystem,
                  std::string("assets://") + std::string(relativePath),
                  filePath,
                  bytes.value(),
                  {},
                  "windows",
                  IMPORTED_ID,
                  subAssets,
                  [known](std::string_view assetPath) -> std::optional<assets::asset_id> {
                      for (const auto &[path, id] : known) {
                          if (path == assetPath) {
                              return id;
                          }
                      }
                      return std::nullopt;
                  }
                );
                core::result<assets::import_output> imported = importer->import(context);
                warnings.assign(context.warnings().begin(), context.warnings().end());
                sideFiles.assign(context.side_files().begin(), context.side_files().end());
                return imported;
            }

            /// <summary>
            /// Writes 'text' as "assets/ui/&lt;name&gt;" and imports it; the one cooked asset it gives.
            /// </summary>
            [[nodiscard]] assets::imported_asset cook(std::string_view name, std::string_view text) {
                write(std::string("ui/") + std::string(name), text);
                core::result<assets::import_output> imported = import(std::string("ui/") + std::string(name));
                REQUIRE_MESSAGE(imported.has_value(), (imported.has_value() ? "" : imported.get_error().message()));
                REQUIRE(imported.value().assets.size() == 1);
                return std::move(imported).value().assets[0];
            }

            /// <summary>
            /// What the registered loader of 'AssetType' makes of a payload (load_cpu, then finalise).
            /// </summary>
            template <typename AssetType>
            [[nodiscard]] core::result<AssetType> load(
              std::span<const std::byte> payload,
              core::uuid id = HUD_ID
            ) const {
                const assets::asset_loader *loader = types.find_loader(assets::asset_type_traits<AssetType>::id());
                REQUIRE(loader != nullptr);
                assets::load_context context = {};
                context.id = id;
                context.type = loader->type();
                core::result<assets::asset_payload> loaded = loader->load_cpu(context, payload);
                if (!loaded.has_value()) {
                    return std::move(loaded).get_error();
                }
                core::result<assets::asset_payload> finalised = loader->finalise({}, std::move(loaded).value());
                if (!finalised.has_value()) {
                    return std::move(finalised).get_error();
                }
                return *assets::payload_as<AssetType>(finalised.value());
            }

            /// <summary>
            /// The HUD fixture, imported and loaded.
            /// </summary>
            [[nodiscard]] ui_document hud() {
                const std::string text = read_fixture("gameplay_hud.ui.json");
                const assets::imported_asset cooked = cook("gameplay_hud.ui.json", text);
                core::result<ui_document> document = load<ui_document>(cooked.payload);
                REQUIRE(document.has_value());
                return std::move(document).value();
            }
    };

    /// <summary>
    /// The diagnostic with that code, or nullptr.
    /// </summary>
    [[nodiscard]] inline const ui_diagnostic *find_diagnostic(
      std::span<const ui_diagnostic> diagnostics,
      std::string_view code
    ) {
        const auto found = std::find_if(diagnostics.begin(), diagnostics.end(), [code](const ui_diagnostic &entry) {
            return entry.code == code;
        });
        return found == diagnostics.end() ? nullptr : &*found;
    }
}
