#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <string_view>

// What the text module registers with the asset system (docs/design/19_ui_system.md 12.1.3, 12.1.10, 12.1.14,
// 12.1.15).
//
//   CONJURE_TRY(text::register_asset_types(types, importers, &jobs));               // engine start-up, main thread
//   CONJURE_TRY(text::install_freetype_component(freetypeLibrary));                 // when the component is present
//   text::uninstall_glyph_rasteriser();                                             // shutdown, before it unloads
//
// Font documents cook only when an export reaches them (COOK_WHEN_REFERENCED); the font files and licence texts they
// name are their importer's sources, never cooked on their own (EXCLUDE_FROM_PACK). A licence text claims no file
// extension: only a committed .meta naming its importer reaches it, so a project's own .txt files stay untouched. The
// font type's pinned fallback is the tofu family (font_family::create_fallback), so text whose font is loading or
// failed draws missing-glyph boxes instead of nothing.
//
// The font type's export inspector names the "freetype" component for a DYNAMIC document, so an export that ships one
// ships the component, and gives one notice per family for the export's content notices. A notice is plain text,
// lines separated by '\n' and no final line end: the family name and the document's asset path ("Inter
// (engine://fonts/inter/inter.font.json)"), then the licence type's display name, then by the type's notice rule
// (12.1.10) the copyright line, a blank line and the licence file's text, and a blank line and the NOTICE file's text,
// for the open licences that require their text (nothing more for CC0-1.0), and last a blank line and licence.notice
// whenever it is not empty (the whole notice of the commercial types). A family whose licence.notice is empty gives no
// notice when its type lists nothing or only that notice (the commercial types).
//
// The inspector refuses the export of a font that may not ship (12.1.10): a licence that is not declared or lets no
// game ship the font, one that allows baked glyphs only with a DYNAMIC document, and an open licence that requires its
// text when that text, or the NOTICE file the document names, cannot be read. The refusal gives every reason with its
// fix. Import, preview and editing work under every type, and a font no export reaches is never inspected.
//
// Import failures join font_error (FONT_FACE_MISSING, FONT_FACE_INVALID, FONT_LICENCE_INVALID,
// FONT_RASTERISER_MISSING, FONT_BAKE_FAILED), and so does a refused component (FONT_RASTERISER_MISMATCH). The
// installed rasteriser is the one the DYNAMIC glyph pool uses (glyph_pool.h) and the import of a RASTER or SDF family
// bakes with; without one, a DYNAMIC family does not load (FONT_RASTERISER_MISSING, one ERROR, and its text draws as
// boxes) and a baked family does not import. A font whose 'fallback' names a document that is not in the project draws
// without it, and its export is refused, until the document is there: the font is then imported again.

namespace conjure::assets {
    class asset_type_registry;
    class importer_registry;
}

namespace conjure::core {
    class dynamic_library;
}

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::text {

    /// <summary>
    /// The asset types the module registers: the font document's cooked family, the font files and the licence
    /// texts a document names.
    /// </summary>
    inline constexpr std::string_view FONT_TYPE_NAME = "conjure.text.font";
    inline constexpr std::string_view FONT_FILE_TYPE_NAME = "conjure.text.font_file";
    inline constexpr std::string_view FONT_LICENCE_TYPE_NAME = "conjure.text.font_licence";

    /// <summary>
    /// The importers' ids: .font.json documents, and the .ttf and .otf files and licence texts they name.
    /// </summary>
    inline constexpr std::string_view FONT_IMPORTER_ID = "conjure.text.font_importer";
    inline constexpr std::string_view FONT_FILE_IMPORTER_ID = "conjure.text.font_file_importer";
    inline constexpr std::string_view FONT_LICENCE_IMPORTER_ID = "conjure.text.font_licence_importer";

    /// <summary>
    /// The runtime component a DYNAMIC font needs in an export (12.1.15).
    /// </summary>
    inline constexpr std::string_view FREETYPE_COMPONENT = "freetype";

    /// <summary>
    /// Registers the three types and their importers. Main thread, from the assets subsystem's startup. A RASTER or SDF
    /// font is baked on 'jobs', which must outlive the importers; without it, on the importing thread alone. Errors are
    /// those of the two registries (TYPE_DUPLICATE, ALREADY_EXISTS, ...).
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> register_asset_types(
      assets::asset_type_registry &types,
      assets::importer_registry &importers,
      core::jobs::job_system *jobs = nullptr
    );

    /// <summary>
    /// Installs the conjure_freetype component as the process's glyph rasteriser: reads its entry points, checks its
    /// identity and replaces any rasteriser installed before. A library whose interface version, interface hash or
    /// FreeType version differs from the engine's, or that lacks the component's entry points, is refused with
    /// FONT_RASTERISER_MISMATCH, the message naming both identities; an unloaded library is INVALID_ARGUMENT, and a
    /// matching component that cannot start its rasteriser is OUT_OF_MEMORY. A refusal leaves the installed
    /// rasteriser as it was. The library must stay loaded until uninstall_glyph_rasteriser(). Main thread, between
    /// frames; called by the engine's startup when it loads the component.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> install_freetype_component(const core::dynamic_library &library);

    /// <summary>
    /// Removes the installed rasteriser; DYNAMIC text then draws nothing until one is installed again. A glyph pool
    /// keeps the rasteriser it picked up, with its contexts and faces, until its next begin_frame() or its
    /// destruction, so the engine's shutdown destroys the UI's pool, then calls this, then unloads the component's
    /// library: no rasteriser code outlives its library. Main thread.
    /// </summary>
    CONJURE_API void uninstall_glyph_rasteriser() noexcept;
}
