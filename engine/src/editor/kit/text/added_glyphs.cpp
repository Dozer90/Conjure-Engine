#include "editor/kit/text/added_glyphs.h"

#include "editor/kit/text/accents.h"
#include "editor/kit/text/imgui_stb.h"
#include "editor/kit/text/latin_characters.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/text/opentype_font.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <utility>

namespace conjure::editor::kit::text {

    namespace {
        /// <summary>
        /// A font file, read when a character first needs it: the start of the editor does not wait for it.
        /// </summary>
        struct added_face {
            std::string name = {};
            std::vector<std::byte> data = {};               // moved into 'font' once read
            conjure::text::opentype_font font = {};
            stbtt_fontinfo info = {};
            bool read = false;
            bool usable = false;

            /// <summary>
            /// The glyph of a character, through the bounds-checked character map; 0 when the face has none. The first
            /// call logs why when the file cannot be read.
            /// </summary>
            [[nodiscard]] u16 glyph_for(char32_t character) {
                if (!read) {
                    read = true;
                    // ImGui does not kern: a font whose kerning is damaged draws its baked characters, so these too.
                    core::result<conjure::text::opentype_font> parsed = conjure::text::opentype_font::parse(
                      std::move(data),
                      conjure::text::character_map_rule::STB_TRUETYPE,
                      conjure::text::kerning_tables::SKIP
                    );
                    data = {};
                    if (parsed.has_value()) {
                        font = std::move(parsed).value();
                        const auto *bytes = reinterpret_cast<const unsigned char *>(font.data().data());
                        usable = stbtt_InitFont(&info, bytes, 0) != 0;
                    }
                    if (!usable) {
                        const std::string reason = parsed.has_value()
                          ? std::string("stb_truetype refuses it")
                          : parsed.get_error().message();
                        CONJURE_LOG_WARN(
                          LOG_EDITOR,
                          "the font file {} gives no letters beyond the common ones: {}",
                          name,
                          reason
                        );
                    }
                }
                return usable ? font.glyph_for(character) : u16{0};
            }

            [[nodiscard]] f32 units_per_em() const noexcept {
                return static_cast<f32>(font.metrics().unitsPerEm);
            }
        };

        struct added_font {
            ImFont *font = nullptr;
            std::vector<usize> faces = {};
            glyph_cells cells = glyph_cells::PROPORTIONAL;
            f32 cell = 0.0f;                                // pixels; 0 until a face is read, or proportional
            bool measured = false;
            bool complete = false;                          // add_all() ran
        };

        enum class add_outcome : u8 {
            ADDED = 0,
            NO_GLYPH,
            NO_ROOM
        };

        [[nodiscard]] bool has_glyph(ImFont &font, char32_t character) {
            return font.FindGlyphNoFallback(static_cast<ImWchar>(character)) != nullptr;
        }

        /// <summary>
        /// Registers the glyph ImFont::AddGlyph appended last in the font's lookup tables. BuildLookupTable() would
        /// do it too, but it walks every codepoint up to the highest one, for each glyph added.
        /// </summary>
        void index_last_glyph(ImFont &font, i32 fallbackIndex) {
            // The glyphs may have moved in memory.
            font.FallbackGlyph = fallbackIndex >= 0 ? &font.Glyphs[fallbackIndex] : nullptr;
            const ImFontGlyph &glyph = font.Glyphs.back();
            const int codepoint = static_cast<int>(glyph.Codepoint);
            const int known = font.IndexAdvanceX.Size;
            font.GrowIndex(codepoint + 1);
            for (int index = known; index < font.IndexAdvanceX.Size; ++index) {
                font.IndexAdvanceX[index] = font.FallbackAdvanceX;
            }
            font.IndexAdvanceX[codepoint] = glyph.AdvanceX;
            font.IndexLookup[codepoint] = static_cast<ImU16>(font.Glyphs.Size - 1);
            const int page = codepoint / 8192;
            font.Used8kPagesMap[page >> 3] = static_cast<ImU8>(font.Used8kPagesMap[page >> 3] | (1 << (page & 7)));
            font.DirtyLookupTables = false;
        }

        /// <summary>
        /// Appends a glyph and registers it. 'config' applies ImGui's own snapping and limits to the advance.
        /// </summary>
        void append_glyph(
          ImFont &font,
          const ImFontConfig *config,
          char32_t character,
          const stbtt_aligned_quad &quad,
          f32 advance
        ) {
            const i32 fallbackIndex = font.FallbackGlyph != nullptr
              ? static_cast<i32>(font.FallbackGlyph - font.Glyphs.Data)
              : -1;
            font.AddGlyph(
              config,
              static_cast<ImWchar>(character),
              quad.x0,
              quad.y0,
              quad.x1,
              quad.y1,
              quad.s0,
              quad.t0,
              quad.s1,
              quad.t1,
              advance
            );
            index_last_glyph(font, fallbackIndex);
        }

        /// <summary>
        /// A copy of 'rows' rows of texels at the top of twice as many, the rest 'empty', in ImGui's memory; the old
        /// texels are freed.
        /// </summary>
        template <typename TexelType>
        void double_rows(TexelType *&texels, usize width, usize rows, TexelType empty) {
            if (texels == nullptr) {
                return;
            }
            const usize count = width * rows;
            auto *doubled = static_cast<TexelType *>(IM_ALLOC(count * 2 * sizeof(TexelType)));
            std::copy_n(texels, count, doubled);
            std::fill_n(doubled + count, count, empty);
            IM_FREE(texels);
            texels = doubled;
        }
    }

    struct added_glyphs::state {
        ImFontAtlas *atlas = nullptr;
        std::vector<std::unique_ptr<added_face>> faces = {};
        std::vector<added_font> fonts = {};
        std::vector<stbrp_node> nodes = {};
        stbrp_context packer = {};              // points into itself and into 'nodes': the state never moves
        f64 averageArea = 1.0;                  // texels of a glyph the build placed
        f64 freeArea = 0.0;                     // texels below them no added glyph took
        f64 roomArea = 0.0;                     // freeArea when the room was last made
        u32 maxTextureSize = 0;
        usize added = 0;
        bool refused = false;                   // a character found no room since the last make_room()
        bool full = false;

        [[nodiscard]] added_font *find(const ImFont &font) noexcept {
            for (added_font &candidate : fonts) {
                if (candidate.font == &font) {
                    return &candidate;
                }
            }
            return nullptr;
        }

        [[nodiscard]] f64 free_glyphs() const noexcept {
            return freeArea / averageArea;
        }

        /// <summary>
        /// The cell of a font of fixed cells: its '0', when '0', 'i' and 'M' advance alike; 0 otherwise.
        /// </summary>
        [[nodiscard]] f32 cell_of(added_font &target) {
            if (!target.measured) {
                target.measured = true;
                added_face &own = *faces[target.faces.front()];
                const u16 zero = own.glyph_for(U'0');
                const u16 narrow = own.glyph_for(U'i');
                const u16 wide = own.glyph_for(U'M');
                const u16 advance = own.font.advance(zero);
                const bool fixed = target.cells == glyph_cells::FIXED && zero != 0 && narrow != 0 && wide != 0 &&
                  own.font.advance(narrow) == advance && own.font.advance(wide) == advance;
                target.cell = fixed ? target.font->GetCharAdvance(static_cast<ImWchar>('0')) : 0.0f;
            }
            return target.cell;
        }

        /// <summary>
        /// stb_truetype's scale of a face for a font: ImGui's own for the font's file, the same em for any other.
        /// </summary>
        [[nodiscard]] f32 raster_scale(added_font &target, added_face &face) {
            added_face &own = *faces[target.faces.front()];
            const ImFontConfig &config = *target.font->Sources;
            const f32 scale = stbtt_ScaleForPixelHeight(&own.info, config.SizePixels * config.RasterizerDensity);
            return &face == &own ? scale : scale * own.units_per_em() / face.units_per_em();
        }

        [[nodiscard]] add_outcome draw(added_font &target, char32_t character, usize faceIndex, u16 glyph);
        void add_space(added_font &target, const space_width &space);
        [[nodiscard]] add_outcome add(added_font &target, char32_t character);
    };

    /// <summary>
    /// Rasterises a face's glyph into free texels and registers it under a character.
    /// </summary>
    add_outcome added_glyphs::state::draw(added_font &target, char32_t character, usize faceIndex, u16 glyph) {
        ImFont &font = *target.font;
        const ImFontConfig &config = *font.Sources;
        added_face &face = *faces[faceIndex];
        const bool own = faceIndex == target.faces.front();
        const bool accent = is_accent(character);
        const f32 cell = cell_of(target);
        const f32 inverseDensity = 1.0f / config.RasterizerDensity;

        const f32 scale = raster_scale(target, face);
        int advanceUnits = 0;
        int bearing = 0;
        stbtt_GetGlyphHMetrics(&face.info, glyph, &advanceUnits, &bearing);
        f32 advance = scale * static_cast<f32>(advanceUnits) * inverseDensity;
        f32 narrowing = 1.0f;
        f32 shift = 0.0f;
        const bool fitsCell = !own && !accent && cell > 0.0f;
        if (fitsCell && advance > cell) {
            narrowing = cell / advance;
        } else if (fitsCell) {
            // Whole raster pixels: the cells are, so a centred glyph stays as sharp as its neighbours.
            shift = ImFloor((cell - advance) * 0.5f * config.RasterizerDensity + 0.5f) * inverseDensity;
        }

        // From here on ImGui's builder: ImFontAtlasBuildWithStbTruetype and stbtt_PackFontRangesRenderIntoRects.
        int oversampleH = 1;
        int oversampleV = 1;
        ImFontAtlasBuildGetOversampleFactors(&config, &oversampleH, &oversampleV);
        const f32 scaleH = scale * narrowing * static_cast<f32>(oversampleH);
        const f32 scaleV = scale * static_cast<f32>(oversampleV);
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        stbtt_GetGlyphBitmapBoxSubpixel(&face.info, glyph, scaleH, scaleV, 0.0f, 0.0f, &left, &top, &right, &bottom);
        stbtt_aligned_quad quad = {};
        if (right > left && bottom > top) {
            const int padding = atlas->TexGlyphPadding;
            const int width = right - left + oversampleH - 1;
            const int height = bottom - top + oversampleV - 1;
            stbrp_rect rect = {};
            rect.w = width + padding;
            rect.h = height + padding;
            // stb_rect_pack asks for no more than its target holds; a hostile font's box may be larger.
            const bool possible = rect.w <= atlas->TexWidth && rect.h <= atlas->TexHeight;
            if (!possible || atlas->TexPixelsAlpha8 == nullptr) {
                return add_outcome::NO_GLYPH;
            }
            (void) stbrp_pack_rects(&packer, &rect, 1);
            if (rect.was_packed == 0) {
                return add_outcome::NO_ROOM;
            }
            freeArea -= static_cast<f64>(rect.w) * static_cast<f64>(rect.h);
            const int x = rect.x + padding;
            const int y = rect.y + padding;
            const usize stride = static_cast<usize>(atlas->TexWidth);
            const usize corner = static_cast<usize>(y) * stride + static_cast<usize>(x);
            unsigned char *alpha = atlas->TexPixelsAlpha8 + corner;
            stbtt_MakeGlyphBitmapSubpixel(
              &face.info,
              alpha,
              width - oversampleH + 1,
              height - oversampleV + 1,
              atlas->TexWidth,
              scaleH,
              scaleV,
              0.0f,
              0.0f,
              glyph
            );
            if (oversampleH > 1) {
                const unsigned int kernel = static_cast<unsigned int>(oversampleH);
                stbtt__h_prefilter(alpha, width, height, atlas->TexWidth, kernel);
            }
            if (oversampleV > 1) {
                const unsigned int kernel = static_cast<unsigned int>(oversampleV);
                stbtt__v_prefilter(alpha, width, height, atlas->TexWidth, kernel);
            }
            if (atlas->TexPixelsRGBA32 != nullptr) {
                // The conversion GetTexDataAsRGBA32 makes from the alpha texels, which it does only once.
                unsigned int *colours = atlas->TexPixelsRGBA32 + corner;
                for (usize row = 0; row < static_cast<usize>(height); ++row) {
                    for (usize column = 0; column < static_cast<usize>(width); ++column) {
                        const usize texel = row * stride + column;
                        colours[texel] = IM_COL32(255, 255, 255, alpha[texel]);
                    }
                }
            }

            const f32 perH = 1.0f / static_cast<f32>(oversampleH);
            const f32 perV = 1.0f / static_cast<f32>(oversampleV);
            const f32 subH = stbtt__oversample_shift(oversampleH);
            const f32 subV = stbtt__oversample_shift(oversampleV);
            const f32 offsetX = config.GlyphOffset.x + shift;
            const f32 offsetY = config.GlyphOffset.y + IM_ROUND(font.Ascent);
            quad.x0 = (static_cast<f32>(left) * perH + subH) * inverseDensity + offsetX;
            quad.y0 = (static_cast<f32>(top) * perV + subV) * inverseDensity + offsetY;
            quad.x1 = (static_cast<f32>(left + width) * perH + subH) * inverseDensity + offsetX;
            quad.y1 = (static_cast<f32>(top + height) * perV + subV) * inverseDensity + offsetY;
            const f32 texelH = 1.0f / static_cast<f32>(atlas->TexWidth);
            const f32 texelV = 1.0f / static_cast<f32>(atlas->TexHeight);
            quad.s0 = static_cast<f32>(x) * texelH;
            quad.t0 = static_cast<f32>(y) * texelV;
            quad.s1 = static_cast<f32>(x + width) * texelH;
            quad.t1 = static_cast<f32>(y + height) * texelV;
        }
        if (accent) {
            append_glyph(font, nullptr, character, quad, 0.0f);
        } else if (fitsCell) {
            append_glyph(font, nullptr, character, quad, cell);
        } else {
            append_glyph(font, &config, character, quad, advance);
        }
        ++added;
        return add_outcome::ADDED;
    }

    /// <summary>
    /// Registers a space no face has: an advance without ink.
    /// </summary>
    void added_glyphs::state::add_space(added_font &target, const space_width &space) {
        ImFont &font = *target.font;
        f32 advance = cell_of(target);
        if (advance <= 0.0f && space.like != 0) {
            advance = font.GetCharAdvance(static_cast<ImWchar>(space.like));
        } else if (advance <= 0.0f) {
            added_face &own = *faces[target.faces.front()];
            const f32 em = raster_scale(target, own) * own.units_per_em() / font.Sources->RasterizerDensity;
            advance = space.ems * em;
        }
        append_glyph(font, font.Sources, space.character, stbtt_aligned_quad{}, advance);
        ++added;
    }

    /// <summary>
    /// Adds a character from the first face that has it, or as what stands in for it.
    /// </summary>
    add_outcome added_glyphs::state::add(added_font &target, char32_t character) {
        // The font's own file gives the scale, the em and the cell, so it is read before any other face draws.
        added_face &own = *faces[target.faces.front()];
        if (const u16 glyph = own.glyph_for(character); glyph != 0) {
            return draw(target, character, target.faces.front(), glyph);
        }
        if (!own.usable) {
            return add_outcome::NO_GLYPH;
        }
        const auto draw_first = [&](char32_t shape) {
            for (const usize face : target.faces) {
                if (const u16 glyph = faces[face]->glyph_for(shape); glyph != 0) {
                    return draw(target, character, face, glyph);
                }
            }
            return add_outcome::NO_GLYPH;
        };
        add_outcome outcome = draw_first(character);
        if (outcome != add_outcome::NO_GLYPH) {
            return outcome;
        }
        for (const space_width &space : SPACE_WIDTHS) {
            if (space.character == character) {
                add_space(target, space);
                return add_outcome::ADDED;
            }
        }
        if (character == NON_BREAKING_HYPHEN) {
            for (const char32_t hyphen : HYPHENS) {
                outcome = draw_first(hyphen);
                if (outcome != add_outcome::NO_GLYPH) {
                    return outcome;
                }
            }
        }
        return add_outcome::NO_GLYPH;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    added_glyphs::added_glyphs() = default;

    added_glyphs::~added_glyphs() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // The atlas and its fonts

    void added_glyphs::reset() noexcept {
        mState.reset();
    }

    void added_glyphs::begin(ImFontAtlas &atlas, i32 usedRows, u32 maxTextureSize) {
        mState.reset();
        const bool built = atlas.IsBuilt() && atlas.TexPixelsAlpha8 != nullptr;
        if (!built || usedRows <= 0 || usedRows > atlas.TexHeight) {
            return;
        }
        mState = std::make_unique<state>();
        state &current = *mState;
        current.atlas = &atlas;
        current.maxTextureSize = maxTextureSize;
        usize glyphs = 0;
        for (const ImFont *font : atlas.Fonts) {
            glyphs += static_cast<usize>(font->Glyphs.Size);
        }
        const f64 width = static_cast<f64>(atlas.TexWidth);
        current.averageArea = std::max(1.0, width * usedRows / static_cast<f64>(std::max<usize>(glyphs, 1)));
        current.freeArea = width * (atlas.TexHeight - usedRows);
        current.roomArea = current.freeArea;

        // One rectangle over the rows the build used: the packer places everything else below it.
        current.nodes.resize(static_cast<usize>(atlas.TexWidth));
        stbrp_init_target(&current.packer, atlas.TexWidth, atlas.TexHeight, current.nodes.data(), atlas.TexWidth);
        stbrp_rect used = {};
        used.w = atlas.TexWidth;
        used.h = usedRows;
        (void) stbrp_pack_rects(&current.packer, &used, 1);
    }

    usize added_glyphs::add_face(std::string_view name, std::span<const std::byte> data) {
        if (mState == nullptr) {
            return 0;
        }
        auto face = std::make_unique<added_face>();
        face->name = name;
        face->data.assign(data.begin(), data.end());
        mState->faces.push_back(std::move(face));
        return mState->faces.size() - 1;
    }

    void added_glyphs::add_font(ImFont &font, std::span<const usize> faces, glyph_cells cells) {
        const bool usable = mState != nullptr && !faces.empty() && font.Sources != nullptr &&
          std::all_of(faces.begin(), faces.end(), [&](usize face) { return face < mState->faces.size(); });
        if (!usable) {
            return;
        }
        added_font target = {};
        target.font = &font;
        target.faces.assign(faces.begin(), faces.end());
        target.cells = cells;
        mState->fonts.push_back(std::move(target));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Adding

    void added_glyphs::prepare(ImFont &font, std::string_view text) {
        if (mState == nullptr) {
            return;
        }
        const char *cursor = text.data();
        const char *const end = text.data() + text.size();
        while (cursor < end) {
            if (static_cast<u8>(*cursor) < 0x80u) {
                ++cursor;
                continue;
            }
            unsigned int character = 0;
            const int length = ImTextCharFromUtf8(&character, cursor, end);
            cursor += std::max(length, 1);
            if (added_on_demand(character) && !has_glyph(font, character)) {
                (void) add(font, character);
            }
        }
    }

    bool added_glyphs::ready(ImFont &font, char32_t character) {
        // ImGui's characters have 16 bits: a wider one must not be taken for the character of its low bits.
        if (character > 0xFFFF) {
            return false;
        }
        return has_glyph(font, character) || (added_on_demand(character) && add(font, character));
    }

    void added_glyphs::add_all(ImFont &font) {
        added_font *target = mState != nullptr ? mState->find(font) : nullptr;
        if (target == nullptr || target->complete) {
            return;
        }
        target->complete = true;
        for (const added_block &block : ADDED_BLOCKS) {
            for (char32_t character = block.first; character <= block.last; ++character) {
                if (!ready(font, character) && mState->refused && grow()) {
                    (void) ready(font, character);
                }
            }
        }
    }

    bool added_glyphs::add(ImFont &font, char32_t character) {
        const bool mainThread = core::jobs::is_main_thread();
        CONJURE_ASSERT(mainThread, "adding a glyph to the font atlas is main-thread only");
        added_font *target = mState != nullptr ? mState->find(font) : nullptr;
        if (target == nullptr || !mainThread) {
            return false;
        }
        const add_outcome outcome = mState->add(*target, character);
        if (outcome == add_outcome::ADDED) {
            ++mRevision;
        }
        mState->refused = mState->refused || outcome == add_outcome::NO_ROOM;
        return outcome == add_outcome::ADDED;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Room

    bool added_glyphs::make_room() {
        if (mState == nullptr) {
            return false;
        }
        const auto short_of_room = [this]() {
            return mState->refused || mState->free_glyphs() < static_cast<f64>(MIN_FREE_GLYPHS) ||
              mState->freeArea < mState->roomArea * 0.5;
        };
        bool grown = false;
        while (short_of_room() && grow()) {
            grown = true;
        }
        if (!grown) {
            mState->full = mState->full || mState->refused;
        }
        return grown;
    }

    bool added_glyphs::grow() {
        ImFontAtlas &atlas = *mState->atlas;
        CONJURE_ASSERT(!atlas.Locked, "the font texture grows between two frames");
        const i32 rows = atlas.TexHeight;
        if (atlas.Locked || static_cast<u64>(rows) * 2 > mState->maxTextureSize) {
            return false;
        }
        const usize width = static_cast<usize>(atlas.TexWidth);
        const usize height = static_cast<usize>(rows);
        double_rows<unsigned char>(atlas.TexPixelsAlpha8, width, height, 0);
        // White without coverage, as ImGui converts an empty texel: black would darken the edges of a glyph beside it.
        double_rows<unsigned int>(atlas.TexPixelsRGBA32, width, height, IM_COL32(255, 255, 255, 0));
        atlas.TexHeight = rows * 2;
        // Halving a coordinate is exact, so every glyph, line and white pixel keeps its texels.
        atlas.TexUvScale.y = 1.0f / static_cast<f32>(atlas.TexHeight);
        atlas.TexUvWhitePixel.y *= 0.5f;
        for (ImVec4 &line : atlas.TexUvLines) {
            line.y *= 0.5f;
            line.w *= 0.5f;
        }
        for (ImFont *font : atlas.Fonts) {
            for (ImFontGlyph &glyph : font->Glyphs) {
                glyph.V0 *= 0.5f;
                glyph.V1 *= 0.5f;
            }
        }
        mState->packer.height = atlas.TexHeight;
        mState->freeArea += static_cast<f64>(atlas.TexWidth) * static_cast<f64>(rows);
        mState->roomArea = mState->freeArea;
        mState->refused = false;
        ++mRevision;
        return true;
    }

    usize added_glyphs::free_glyphs() const noexcept {
        return mState != nullptr ? static_cast<usize>(std::max(0.0, mState->free_glyphs())) : 0;
    }

    bool added_glyphs::full() const noexcept {
        return mState != nullptr && mState->full;
    }

    usize added_glyphs::size() const noexcept {
        return mState != nullptr ? mState->added : 0;
    }
}
