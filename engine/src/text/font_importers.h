#pragma once

#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The importers and the loader register.cpp registers (register.h; docs/design/19_ui_system.md 12.1.14): the font
// document's importer (font_importer.cpp), the font file's (font_file_importer.cpp), the licence text's
// (font_licence.cpp) and the family's loader (font_importer.cpp).

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::text::detail {

    struct font_family_data;

    inline constexpr u32 FONT_IMPORTER_VERSION = 3;
    inline constexpr u32 FONT_FILE_IMPORTER_VERSION = 2;
    inline constexpr u32 FONT_LICENCE_IMPORTER_VERSION = 1;

    /// <summary>
    /// The version of the font type's cooked payload (asset_type_desc::version).
    /// </summary>
    inline constexpr u32 FONT_TYPE_VERSION = 3;

    /// <summary>
    /// A font's family name from its 'name' table: the typographic family (name ID 16), else the family (1); a
    /// Windows or Unicode record (UTF-16) before a Macintosh Roman one, US English first. Control characters become
    /// spaces. Empty when the table has neither.
    /// </summary>
    [[nodiscard]] std::string read_font_family_name(std::span<const std::byte> nameTable);

    /// <summary>
    /// `.font.json`: the document, its faces, its licence and NOTICE texts and its generated glyph list, cooked into a
    /// family payload (font_family_data.h) that depends on the fallback documents. A fallback path with no document is
    /// a warning, and the export refuses the font; the path is watched, so the document's appearance imports the font
    /// again. A baked family is baked on 'jobs', the calling thread helping, or on that thread alone when it is null.
    /// </summary>
    class font_importer final : public assets::asset_importer {
        private:
            core::jobs::job_system *mJobs = nullptr;

        public:
            explicit font_importer(core::jobs::job_system *jobs) noexcept;
            ~font_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    /// <summary>
    /// `.ttf` and `.otf`: the font check, and the facts a game maker reads about the file, as canonical JSON:
    /// "family", "style", "version", "copyright", "licence" and "licenceUrl" from its names ("" when it has none);
    /// "fsType" (what the file says about embedding), "weight" (400 is regular, 700 bold) and "italic"; "variable";
    /// "glyphCount", "unitsPerEm", "ascender", "descender" and "kerning"; and "coverage", per glyph set how many of
    /// its characters have a glyph.
    /// </summary>
    class font_file_importer final : public assets::asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    /// <summary>
    /// A licence text a font document names: checked to be UTF-8 and kept as it is. Claims no extension.
    /// </summary>
    class font_licence_importer final : public assets::asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override;
    };

    /// <summary>
    /// The family loader: decodes the payload, stamps a new identity and, once the fallbacks have loaded or failed,
    /// flattens them into the family's chain, skipping the ones that failed. A DYNAMIC family fails with
    /// FONT_RASTERISER_MISSING while no rasteriser is installed. The type's fallback is the tofu family.
    /// </summary>
    class font_family_loader final
        : public assets::typed_asset_loader<font_family, std::shared_ptr<font_family_data>> {
        protected:
            [[nodiscard]] core::result<std::shared_ptr<font_family_data>> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;

            [[nodiscard]] core::result<font_family> finalise_typed(
              const assets::finalise_context &context,
              std::shared_ptr<font_family_data> &&intermediate
            ) const override;

            [[nodiscard]] std::optional<font_family> create_fallback_typed() const override;
    };
}
