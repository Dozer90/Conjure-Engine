#pragma once

#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The UI module's importers and loaders (register.h): `.ui.json` to a cooked program (model/program.h), and
// `.uiregistry.json` to a cooked registry, whose bytes are, little-endian:
//
//   u32 magic "CUIR", u32 UI_REGISTRY_COOKED_VERSION, u32 count, then per registration:
//   u32 name byte count, the name, u64 document id high, u64 low, u8 registry_create

namespace conjure::ui::detail {

    inline constexpr u32 UI_DOCUMENT_IMPORTER_VERSION = 3;
    inline constexpr u32 UI_REGISTRY_IMPORTER_VERSION = 1;
    inline constexpr u32 UI_CONTRACTS_IMPORTER_VERSION = 1;
    inline constexpr u32 UI_REGISTRY_COOKED_MAGIC = 0x52495543u;     // "CUIR"
    inline constexpr u32 UI_REGISTRY_COOKED_VERSION = 1;
    // Only a registry with a start screen appends its name (u32 byte count, then UTF-8).
    inline constexpr u32 UI_REGISTRY_WITH_START = 2;

    struct parsed_document;

    /// <summary>
    /// Refuses a read document that holds a form the reader set aside, which this version of the engine does not run
    /// (parsed_document::later): one UI_NOT_YET_SUPPORTED each, and DOCUMENT_INVALID. The import and the facade
    /// generator ask it after the reader found nothing wrong, so a malformed member is reported as malformed.
    /// </summary>
    [[nodiscard]] core::result<void> check_supported(
      const parsed_document &document,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    );

    class ui_document_importer final : public assets::asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    class ui_registry_importer final : public assets::asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    /// <summary>
    /// `.contracts.json`: the hash of the file, 16 hexadecimal digits. The editor alone reads the manifest, so a text
    /// that is none is no failed import.
    /// </summary>
    class ui_contracts_importer final : public assets::asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] bool never_packed() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    class ui_document_loader final : public assets::typed_asset_loader<ui_document, ui_document> {
        protected:
            [[nodiscard]] core::result<ui_document> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;

            [[nodiscard]] core::result<ui_document> finalise_typed(
              const assets::finalise_context &context,
              ui_document &&intermediate
            ) const override;

            [[nodiscard]] std::optional<ui_document> create_fallback_typed() const override;
    };

    class ui_registry_loader final : public assets::typed_asset_loader<registry_asset, registry_asset> {
        protected:
            [[nodiscard]] core::result<registry_asset> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;

            [[nodiscard]] core::result<registry_asset> finalise_typed(
              const assets::finalise_context &context,
              registry_asset &&intermediate
            ) const override;

            [[nodiscard]] std::optional<registry_asset> create_fallback_typed() const override;
    };

    /// <summary>
    /// The cooked bytes of a resolved registry.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> encode_registry(const registry_asset &registry);

    /// <summary>
    /// Reads cooked registry bytes; DOCUMENT_INVALID for bytes this build did not write.
    /// </summary>
    [[nodiscard]] core::result<registry_asset> decode_registry(std::span<const std::byte> payload);
}
