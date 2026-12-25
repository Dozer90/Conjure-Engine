#pragma once

#include "font_family_data.h"
#include "glyph_rasteriser.h"

#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The bake of a RASTER or SDF family's glyph images at import (docs/design/19_ui_system.md 12.1.3, 12.1.4). It measures
// every image, packs them in one fixed order, and only then renders them, each into its own rectangle, so the pages
// come out the same whatever the number of threads, and a family that does not fit fails before it is rendered.

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::text::detail {

    /// <summary>
    /// A face to bake: its style, its font program (kept alive by the caller) and its glyphs, each once, in the order
    /// they are packed.
    /// </summary>
    struct glyph_bake_face {
        font_face_style style = font_face_style::REGULAR;
        std::span<const std::byte> program = {};
        std::vector<u16> glyphs = {};
    };

    /// <summary>
    /// What to bake. The sizes are ascending, each once; an SDF bake has one, the em of its fields.
    /// </summary>
    struct glyph_bake_desc {
        font_render_mode mode = font_render_mode::RASTER;
        font_hinting hinting = font_hinting::LIGHT;     // of a RASTER bake
        bool antialias = true;                          // of a RASTER bake; false: coverage of a half and more is 255
        u32 subpixelBelowPx = DEFAULT_SUBPIXEL_BELOW_PX;
        u32 spreadPx = 0;                               // of an SDF bake
        u32 pageSize = DEFAULT_ATLAS_PAGE_SIZE;
        u32 paddingPx = DEFAULT_ATLAS_PADDING_PX;
        u32 maxPages = DEFAULT_ATLAS_MAX_PAGES;
        std::vector<u16> bucketsQuarterPx = {};
        std::vector<glyph_bake_face> faces = {};
    };

    /// <summary>
    /// What went wrong with single glyphs of a face: the ones the rasteriser refused at a size or at all of them, and
    /// the ones whose distance field is wrong somewhere, which are drawn as they are.
    /// </summary>
    struct glyph_bake_faults {
        std::vector<u16> refused = {};                  // each once, in the order they were met
        std::string refusal = {};                       // why the first one was refused
        usize flawed = 0;
        u16 firstFlawed = 0;
    };

    /// <summary>
    /// A finished bake: the family's atlas, and the faults by face style.
    /// </summary>
    struct glyph_bake_result {
        font_atlas_data atlas = {};
        std::array<glyph_bake_faults, static_cast<usize>(font_face_style::COUNT)> faults = {};
    };

    /// <summary>
    /// Why a bake stopped, and the style of the face it stopped at.
    /// </summary>
    struct glyph_bake_failure {
        font_face_style style = font_face_style::REGULAR;
        font_error code = font_error::FONT_BAKE_FAILED;
        std::string message = {};
    };

    /// <summary>
    /// The most work of all images of one bake together, in distances of a field (glyph_image_info::work): up to some
    /// 35 minutes of one processor core (Windows, Development build). 21,000 characters as heavy as the engine
    /// font's heaviest glyph take a sixth of it at the default em.
    /// </summary>
    inline constexpr u64 GLYPH_BAKE_MAX_WORK = u64{1} << 35;

    /// <summary>
    /// Bakes the faces. FONT_BAKE_FAILED for an image larger than a page, for images that do not fit the pages and for
    /// images that take more than GLYPH_BAKE_MAX_WORK together, before any is rendered;
    /// FONT_FACE_INVALID for a font program the rasteriser does not open. Runs on 'jobs' as well when it is not null;
    /// the result does not depend on it. A failure is written to 'outFailure', and nothing is returned.
    /// </summary>
    [[nodiscard]] std::optional<glyph_bake_result> bake_glyphs(
      glyph_rasteriser &rasteriser,
      const glyph_bake_desc &desc,
      core::jobs::job_system *jobs,
      glyph_bake_failure &outFailure
    );
}
