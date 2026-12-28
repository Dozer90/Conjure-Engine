#pragma once

#include "conjure/core/api.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <vector>

namespace conjure::renderer {

    /// <summary>
    /// One inclusive, one-based range in a sheet, played in reading order.
    /// </summary>
    struct sprite_clip {
        std::string name = {};
        u32 first = 1;
        u32 last = 1;
        u32 fps = 12;

        [[nodiscard]] bool operator==(const sprite_clip &) const noexcept = default;
    };

    /// <summary>
    /// A cut resolved against the oriented image. Width and height measure one complete cell in pixels.
    /// </summary>
    struct CONJURE_API sprite_grid {
        u32 columns = 1;
        u32 rows = 1;
        u32 width = 1;
        u32 height = 1;
        u32 margin = 0;
        u32 spacing = 0;
        u32 unusedRight = 0;
        u32 unusedBottom = 0;

        /// <summary>
        /// The zero-based cell's UV edges. Linear filtering samples no closer than half a pixel to an edge.
        /// </summary>
        [[nodiscard]] math::vec4 uv(u32 index, bool linear) const noexcept;
    };

    /// <summary>
    /// The picture's spriteSheet import setting. In cell mode x and y are pixel sizes, otherwise counts.
    /// </summary>
    struct CONJURE_API sprite_sheet {
        static constexpr u32 MAX_FRAMES = 4096;
        static constexpr u32 MAX_CLIPS = 128;

        bool cellSize = false;
        u32 x = 1;
        u32 y = 1;
        u32 margin = 0;
        u32 spacing = 0;
        std::vector<std::string> names = {};
        std::vector<sprite_clip> clips = {};

        [[nodiscard]] bool operator==(const sprite_sheet &) const noexcept = default;

        /// <summary>
        /// Checks sheet settings independently of the picture. An omitted names array requests numbered frames.
        /// </summary>
        [[nodiscard]] static core::result<sprite_sheet> from_json(const core::json::value &source);

        /// <summary>
        /// Writes a complete cut for the texture importer and the cooked texture.
        /// </summary>
        void to_json(core::json::writer &out) const;

        /// <summary>
        /// Counts whole cells from the top left. Fails with INVALID_ARGUMENT for a partial grid, no whole
        /// cells, more than MAX_FRAMES, or names or clips that no longer fit.
        /// </summary>
        [[nodiscard]] core::result<sprite_grid> layout(u32 width, u32 height) const;
    };

}
