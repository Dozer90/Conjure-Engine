#pragma once

#include "conjure/testing/doctest.h"
#include "fake_glyph_rasteriser.h"

#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_payload.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "text/font_family_data.h"
#include "text/glyph_rasteriser.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Shared by the text tests that import font documents: a memory file system, the text module's types and importers
// registered as the engine registers them, and an import and a load through them (register.h).

namespace conjure::text::testing {

    [[nodiscard]] inline std::vector<std::byte> bytes_of(std::string_view text) {
        std::vector<std::byte> bytes = {};
        bytes.reserve(text.size());
        for (const char character : text) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        return bytes;
    }

    /// <summary>
    /// How many warnings a build logs where a development build logs 'count' that a Distribution build leaves out.
    /// </summary>
    [[nodiscard]] constexpr u32 reports(u32 count) noexcept {
        return CONJURE_DEV_TOOLS_ENABLED ? count : 0;
    }

    /// <summary>
    /// A font document under "assets/fonts/" with its face and, optionally, its licence.
    /// </summary>
    [[nodiscard]] inline std::string font_document_text(
      std::string_view face = "face.ttf",
      std::string_view extraMembers = {}
    ) {
        std::string text = R"({"format": "conjure.font", "version": 1, "faces": {"regular": ")";
        text += face;
        text += "\"}";
        if (!extraMembers.empty()) {
            text += ", ";
            text += extraMembers;
        }
        text += "}";
        return text;
    }

    /// <summary>
    /// A family whose payload is a copy of this one's, changed by 'edit' and with an identity of its own.
    /// </summary>
    template <typename Edit>
    [[nodiscard]] font_family edited_family(const font_family &family, Edit edit) {
        std::shared_ptr<detail::font_family_data> data =
          std::make_shared<detail::font_family_data>(CONJURE_REQUIRE_NOT_NULL(family.data().get()));
        data->identity = detail::next_font_family_identity();
        edit(*data);
        return font_family(std::move(data));
    }

    /// <summary>
    /// The family with these families as the rest of its chain.
    /// </summary>
    [[nodiscard]] inline font_family with_chain(const font_family &family, const std::vector<font_family> &chain) {
        return edited_family(family, [&chain](detail::font_family_data &data) { data.chain = chain; });
    }

    /// <summary>
    /// The registries with the text module's types and importers, over a memory file system.
    /// </summary>
    class text_import_fixture {
        public:
            core::vfs::memory_file_system fileSystem = {};
            assets::asset_type_registry types = {};
            assets::importer_registry importers = {};
            std::vector<std::string> warnings = {};
            std::vector<std::string> sideFiles = {};

        public:
            text_import_fixture() {
                const core::result<void> registered = register_asset_types(types, importers);
                REQUIRE(registered.has_value());
            }

        public:
            void write(std::string_view filePath, std::span<const std::byte> bytes) {
                REQUIRE(fileSystem.write_file(filePath, bytes).has_value());
            }

            void write(std::string_view filePath, std::string_view text) {
                write(filePath, bytes_of(text));
            }

            /// <summary>
            /// Imports "assets/<relativePath>" with the importer 'importerId'; 'warnings' and 'sideFiles' receive the
            /// import's (side files by asset path).
            /// </summary>
            [[nodiscard]] core::result<assets::import_output> import(
              std::string_view importerId,
              std::string_view relativePath
            ) {
                const assets::asset_importer *importer = importers.find(importerId);
                REQUIRE(importer != nullptr);
                const std::string filePath = std::string("assets/") + std::string(relativePath);
                core::result<std::vector<std::byte>> bytes = fileSystem.read_file(filePath);
                REQUIRE(bytes.has_value());
                assets::sub_asset_table subAssets = {};
                assets::import_context context(
                  fileSystem,
                  std::string("assets://") + std::string(relativePath),
                  filePath,
                  bytes.value(),
                  {},
                  "windows",
                  core::uuid(7, 7),
                  subAssets,
                  {}
                );
                core::result<assets::import_output> output = importer->import(context);
                warnings.assign(context.warnings().begin(), context.warnings().end());
                sideFiles.assign(context.side_files().begin(), context.side_files().end());
                return output;
            }

            /// <summary>
            /// The family the registered loader makes of a payload (load_cpu, then finalise). A DYNAMIC family loads
            /// only while a rasteriser is installed, as the engine installs one before it loads assets; where the case
            /// has none, the fake is installed for the load.
            /// </summary>
            [[nodiscard]] core::result<font_family> load(std::span<const std::byte> payload) const {
                std::optional<scoped_fake_rasteriser> fake = {};
                if (detail::installed_glyph_rasteriser() == nullptr) {
                    fake.emplace();
                }
                const assets::asset_loader *loader = types.find_loader(assets::make_asset_type_id(FONT_TYPE_NAME));
                REQUIRE(loader != nullptr);
                assets::load_context context = {};
                context.type = loader->type();
                core::result<assets::asset_payload> loaded = loader->load_cpu(context, payload);
                if (!loaded.has_value()) {
                    return std::move(loaded).get_error();
                }
                core::result<assets::asset_payload> finalised = loader->finalise({}, std::move(loaded).value());
                if (!finalised.has_value()) {
                    return std::move(finalised).get_error();
                }
                return *assets::payload_as<font_family>(finalised.value());
            }

            /// <summary>
            /// Writes a face and a document naming it under "assets/fonts/", imports the document and loads it.
            /// </summary>
            [[nodiscard]] font_family family_of(std::span<const std::byte> face, std::string_view extraMembers = {}) {
                write("assets/fonts/face.ttf", face);
                write("assets/fonts/test.font.json", font_document_text("face.ttf", extraMembers));
                core::result<assets::import_output> imported = import(FONT_IMPORTER_ID, "fonts/test.font.json");
                REQUIRE(imported.has_value());
                REQUIRE(imported.value().assets.size() == 1);
                core::result<font_family> family = load(imported.value().assets[0].payload);
                REQUIRE(family.has_value());
                return std::move(family).value();
            }
    };
}
