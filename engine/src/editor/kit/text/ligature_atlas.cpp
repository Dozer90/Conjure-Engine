#include "editor/kit/text/ligature_atlas.h"

#include "conjure/core/platform_detect.h"

#include <imgui.h>
#include <imgui_internal.h>

// stb_rect_pack and stb_truetype configured exactly as ImGui configures them in imgui_draw.cpp (its assert, its sort,
// its allocator, its maths), compiled as static functions of this file: ImGui keeps its own copies static too, so the
// two never meet, and both the packing predict_packing foresees and the alternates' pixels come from the same code as
// ImGui's. stb_rect_pack comes first, as in imgui_draw.cpp, so stb_truetype uses it rather than its own stand-in.
// stb's implementations are C: their own casts around these macros are C casts, and GCC reports a warning inside a
// macro expansion at the macro's definition, which is here and not in the third-party header, so -Wold-style-cast is
// silenced for this block alone (Clang counts the expansions as the system header's and is silent).
#if CONJURE_COMPILER_GCC
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
#define STBRP_STATIC
#define STBRP_ASSERT(x) do { IM_ASSERT(x); } while (0)
#define STBRP_SORT ImQsort
#define STB_RECT_PACK_IMPLEMENTATION
#include <imstb_rectpack.h>

#define STBTT_malloc(x, u) ((void) (u), IM_ALLOC(x))
#define STBTT_free(x, u) ((void) (u), IM_FREE(x))
#define STBTT_assert(x) IM_ASSERT(x)
#define STBTT_fmod(x, y) ImFmod(x, y)
#define STBTT_sqrt(x) ImSqrt(x)
#define STBTT_pow(x, y) ImPow(x, y)
#define STBTT_fabs(x) ImFabs(x)
#define STBTT_ifloor(x) (static_cast<int>(ImFloor(x)))
#define STBTT_iceil(x) (static_cast<int>(ImCeil(x)))
#define STBTT_strlen(x) ImStrlen(x)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>
#if CONJURE_COMPILER_GCC
    #pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <climits>
#include <cmath>
#include <format>

namespace conjure::editor::kit::text {

    namespace {
        /// <summary>
        /// One font source of the atlas as the builder reads it: its font, its glyphs' rectangles, in ascending
        /// codepoint order as ImGui lists them.
        /// </summary>
        struct source_glyphs {
            stbtt_fontinfo info = {};
            std::vector<unsigned int> codepoints = {};
            usize firstRect = 0;
        };

        /// <summary>
        /// stb_truetype over a font's bytes; false when it cannot read them (the font loader already checked the
        /// tables it reads).
        /// </summary>
        [[nodiscard]] bool open_font(const code_ligatures &ligatures, stbtt_fontinfo &outInfo) noexcept {
            const std::span<const std::byte> data = ligatures.font().data();
            if (data.empty()) {
                return false;
            }
            const auto *bytes = reinterpret_cast<const unsigned char *>(data.data());
            return stbtt_InitFont(&outInfo, bytes, 0) != 0;
        }

        /// <summary>
        /// True when the atlas builds with ImGui's stb_truetype builder, the one predict_packing runs: the default,
        /// or a builder whose build function is that one.
        /// </summary>
        [[nodiscard]] bool builds_with_stb_truetype(const ImFontAtlas &atlas) {
            const ImFontBuilderIO *own = ImFontAtlasGetBuilderForStbTruetype();
            return atlas.FontBuilderIO == nullptr || atlas.FontBuilderIO->FontBuilder_Build == own->FontBuilder_Build;
        }

        /// <summary>
        /// Steps 1 to 3 of the builder: the codepoints of every source that its font maps, a codepoint an earlier
        /// source of the same font already gives skipped. False where the builder would assert.
        /// </summary>
        [[nodiscard]] bool gather_codepoints(ImFontAtlas &atlas, std::vector<source_glyphs> &outSources) {
            outSources.resize(static_cast<usize>(atlas.Sources.Size));
            std::vector<std::vector<bool>> given(static_cast<usize>(atlas.Fonts.Size));
            std::vector<unsigned int> highest(static_cast<usize>(atlas.Fonts.Size), 0);
            std::vector<const ImWchar *> ranges(outSources.size(), nullptr);
            std::vector<usize> destinations(outSources.size(), 0);
            for (usize index = 0; index < outSources.size(); ++index) {
                const ImFontConfig &source = atlas.Sources[static_cast<int>(index)];
                const auto found = std::find(atlas.Fonts.begin(), atlas.Fonts.end(), source.DstFont);
                if (source.DstFont == nullptr || found == atlas.Fonts.end() || source.FontData == nullptr) {
                    return false;
                }
                destinations[index] = static_cast<usize>(found - atlas.Fonts.begin());
                const auto *data = static_cast<const unsigned char *>(source.FontData);
                const int offset = stbtt_GetFontOffsetForIndex(data, source.FontNo);
                if (offset < 0 || stbtt_InitFont(&outSources[index].info, data, offset) == 0) {
                    return false;
                }
                ranges[index] = source.GlyphRanges != nullptr ? source.GlyphRanges : atlas.GetGlyphRangesDefault();
                for (const ImWchar *range = ranges[index]; range[0] != 0 && range[1] != 0; range += 2) {
                    if (range[0] > range[1]) {
                        return false;
                    }
                    highest[destinations[index]] = std::max<unsigned int>(highest[destinations[index]], range[1]);
                }
            }
            for (usize index = 0; index < outSources.size(); ++index) {
                std::vector<bool> &destination = given[destinations[index]];
                if (destination.empty()) {
                    destination.assign(static_cast<usize>(highest[destinations[index]]) + 1, false);
                }
                std::vector<unsigned int> &codepoints = outSources[index].codepoints;
                for (const ImWchar *range = ranges[index]; range[0] != 0 && range[1] != 0; range += 2) {
                    for (unsigned int codepoint = range[0]; codepoint <= range[1]; ++codepoint) {
                        const int character = static_cast<int>(codepoint);
                        if (destination[codepoint] || stbtt_FindGlyphIndex(&outSources[index].info, character) == 0) {
                            continue;
                        }
                        destination[codepoint] = true;
                        codepoints.push_back(codepoint);
                    }
                }
                // ImGui lists a source's glyphs from a bit set, in ascending order.
                std::sort(codepoints.begin(), codepoints.end());
            }
            return true;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Packing

    atlas_packing predict_packing(ImFontAtlas &atlas, std::span<const rectangle_size> extra) {
        atlas_packing packing = {};
        if (!builds_with_stb_truetype(atlas) || atlas.Sources.Size == 0) {
            return packing;
        }
        ImFontAtlasBuildInit(&atlas);
        std::vector<source_glyphs> sources = {};
        if (!gather_codepoints(atlas, sources)) {
            return packing;
        }
        packing.known = true;

        // Step 4: every glyph's rectangle at its source's raster scale and oversampling, and the surface of all of
        // them and of the custom rectangles, which picks the texture width. ImGui sums it in an int: a surface past
        // that is more than any texture it packs into holds anyway.
        const int padding = atlas.TexGlyphPadding;
        std::vector<stbrp_rect> glyphRects = {};
        i64 surface = 0;
        for (usize index = 0; index < sources.size(); ++index) {
            source_glyphs &glyphs = sources[index];
            glyphs.firstRect = glyphRects.size();
            const ImFontConfig &source = atlas.Sources[static_cast<int>(index)];
            int oversampleH = 1;
            int oversampleV = 1;
            ImFontAtlasBuildGetOversampleFactors(&source, &oversampleH, &oversampleV);
            const f32 pixels = source.SizePixels * source.RasterizerDensity;
            const f32 scale = source.SizePixels > 0.0f ? stbtt_ScaleForPixelHeight(&glyphs.info, pixels)
                                                       : stbtt_ScaleForMappingEmToPixels(&glyphs.info, -pixels);
            const f32 scaleH = scale * static_cast<f32>(oversampleH);
            const f32 scaleV = scale * static_cast<f32>(oversampleV);
            for (const unsigned int codepoint : glyphs.codepoints) {
                const int glyph = stbtt_FindGlyphIndex(&glyphs.info, static_cast<int>(codepoint));
                int left = 0;
                int top = 0;
                int right = 0;
                int bottom = 0;
                stbtt_GetGlyphBitmapBoxSubpixel(
                  &glyphs.info,
                  glyph,
                  scaleH,
                  scaleV,
                  0.0f,
                  0.0f,
                  &left,
                  &top,
                  &right,
                  &bottom
                );
                stbrp_rect rect = {};
                rect.w = right - left + padding + oversampleH - 1;
                rect.h = bottom - top + padding + oversampleV - 1;
                surface += static_cast<i64>(rect.w) * static_cast<i64>(rect.h);
                glyphRects.push_back(rect);
            }
        }
        std::vector<stbrp_rect> customRects = {};
        customRects.reserve(static_cast<usize>(atlas.CustomRects.Size) + extra.size());
        for (const ImFontAtlasCustomRect &rectangle : atlas.CustomRects) {
            stbrp_rect rect = {};
            rect.w = rectangle.Width + padding;
            rect.h = rectangle.Height + padding;
            customRects.push_back(rect);
        }
        for (const rectangle_size &size : extra) {
            stbrp_rect rect = {};
            rect.w = size.width + padding;
            rect.h = size.height + padding;
            customRects.push_back(rect);
        }
        for (const stbrp_rect &rect : customRects) {
            surface += static_cast<i64>(rect.w) * static_cast<i64>(rect.h);
        }
        packing.rectangles.resize(customRects.size());
        if (surface > INT_MAX) {
            return packing;
        }
        // ImGui's expression, its float conversions included.
        const int surfaceSqrt = static_cast<int>(ImSqrt(static_cast<f32>(surface))) + 1;
        const f32 side = static_cast<f32>(surfaceSqrt);
        int width = 512;
        if (atlas.TexDesiredWidth > 0) {
            width = atlas.TexDesiredWidth;
        } else if (side >= 4096 * 0.7f) {
            width = 4096;
        } else if (side >= 2048 * 0.7f) {
            width = 2048;
        } else if (side >= 1024 * 0.7f) {
            width = 1024;
        }
        packing.width = width;

        // Steps 5 and 6: the custom rectangles first, into an empty packer as wide as the texture (stbtt_PackBegin
        // without padding: a node per column), then each source's glyphs.
        std::vector<stbrp_node> nodes(static_cast<usize>(width));
        stbrp_context context = {};
        stbrp_init_target(&context, width, ATLAS_MAX_HEIGHT, nodes.data(), width);
        bool placed = true;
        i32 height = 0;
        const auto place = [&](std::span<stbrp_rect> rects) {
            if (rects.empty()) {
                return;
            }
            (void) stbrp_pack_rects(&context, rects.data(), static_cast<int>(rects.size()));
            for (const stbrp_rect &rect : rects) {
                if (rect.was_packed == 0) {
                    placed = false;
                    continue;
                }
                height = std::max(height, rect.y + rect.h);
            }
        };
        place(customRects);
        for (usize index = 0; index < customRects.size(); ++index) {
            const stbrp_rect &rect = customRects[index];
            if (rect.was_packed != 0) {
                packing.rectangles[index] = rectangle_place{rect.x, rect.y, true};
            }
        }
        for (const source_glyphs &glyphs : sources) {
            place(std::span<stbrp_rect>(glyphRects).subspan(glyphs.firstRect, glyphs.codepoints.size()));
        }
        packing.height = height;
        // Step 7: the texture ImGui allocates, exactly as it rounds the rows.
        const bool exactRows = (atlas.Flags & ImFontAtlasFlags_NoPowerOfTwoHeight) != 0;
        packing.textureHeight = exactRows ? height + 1 : ImUpperPowerOfTwo(height);
        packing.placed = placed;
        return packing;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    ligature_glyphs::ligature_glyphs() = default;

    ligature_glyphs::~ligature_glyphs() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    bool ligature_glyphs::reserve(
      ImFontAtlas &atlas,
      ImFont *font,
      const code_ligatures &ligatures,
      f32 sizePixels,
      f32 rasterizerDensity,
      u32 maxTextureSize
    ) {
        mSlots.clear();
        mRefusal.clear();
        mFont = nullptr;
        mLigatures = nullptr;
        if (font == nullptr || !ligatures.active() || !(sizePixels > 0.0f) || !std::isfinite(sizePixels)) {
            return false;
        }
        stbtt_fontinfo info = {};
        if (!open_font(ligatures, info)) {
            return false;
        }
        mDensity = std::isfinite(rasterizerDensity) && rasterizerDensity > 0.0f ? rasterizerDensity : 1.0f;

        // As ImGui's builder does: the ascent rounded up at the font's own scale places the baseline, and glyphs are
        // packed at the raster scale and scaled back by the density.
        const f32 layoutScale = stbtt_ScaleForPixelHeight(&info, sizePixels);
        mRasterScale = stbtt_ScaleForPixelHeight(&info, sizePixels * mDensity);
        if (!std::isfinite(layoutScale) || !std::isfinite(mRasterScale) || !(mRasterScale > 0.0f)) {
            return false;
        }
        int ascent = 0;
        int descent = 0;
        int lineGap = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
        const f32 baseline = IM_ROUND(ImCeil(static_cast<f32>(ascent) * layoutScale));
        const f32 inverseDensity = 1.0f / mDensity;
        const i64 maxUnits = static_cast<i64>(MAX_ALTERNATE_EMS) * ligatures.font().metrics().unitsPerEm;

        // Every box first: one that is too large turns this font's alternates off before anything is reserved.
        std::vector<glyph_slot> slots = {};
        std::vector<rectangle_size> sizes = {};
        slots.reserve(ligatures.alternates().size());
        for (const alternate_glyph &alternate : ligatures.alternates()) {
            int unitsLeft = 0;
            int unitsBottom = 0;
            int unitsRight = 0;
            int unitsTop = 0;
            (void) stbtt_GetGlyphBox(&info, alternate.glyph, &unitsLeft, &unitsBottom, &unitsRight, &unitsTop);
            const i64 unitsWidth = static_cast<i64>(unitsRight) - unitsLeft;
            const i64 unitsHeight = static_cast<i64>(unitsTop) - unitsBottom;
            if (unitsWidth > maxUnits || unitsHeight > maxUnits) {
                mRefusal = std::format(
                  "its alternate glyph {} is {} x {} units, more than the {} em ({} units) on a side the kit bakes",
                  alternate.glyph,
                  unitsWidth,
                  unitsHeight,
                  MAX_ALTERNATE_EMS,
                  maxUnits
                );
                return false;
            }

            int left = 0;
            int top = 0;
            int right = 0;
            int bottom = 0;
            stbtt_GetGlyphBitmapBox(&info, alternate.glyph, mRasterScale, mRasterScale, &left, &top, &right, &bottom);
            int advanceUnits = 0;
            int bearing = 0;
            stbtt_GetGlyphHMetrics(&info, alternate.glyph, &advanceUnits, &bearing);

            glyph_slot slot = {};
            slot.glyph = alternate.glyph;
            slot.codepoint = alternate.codepoint;
            slot.width = right - left;
            slot.height = bottom - top;
            slot.left = static_cast<f32>(left) * inverseDensity;
            slot.top = static_cast<f32>(top) * inverseDensity + baseline;
            // stb_truetype's packed advance, scaled back and snapped as PixelSnapH snaps it.
            const f32 packedAdvance = mRasterScale * static_cast<f32>(advanceUnits);
            slot.advance = IM_ROUND(packedAdvance * inverseDensity);
            if (slot.width > MAX_ALTERNATE_PIXELS || slot.height > MAX_ALTERNATE_PIXELS) {
                mRefusal = std::format(
                  "its alternate glyph {} would be {} x {} pixels at this size, more than the {} the kit bakes",
                  alternate.glyph,
                  slot.width,
                  slot.height,
                  MAX_ALTERNATE_PIXELS
                );
                return false;
            }
            if (slot.width > 0 && slot.height > 0) {
                sizes.push_back(rectangle_size{slot.width, slot.height});
            }
            slots.push_back(slot);
        }

        // ImGui's own packing over the atlas as it will build, these alternates added: every custom rectangle (an
        // unplaced one makes ImGui assert) and every glyph (one the alternates crowded out would be lost) must land,
        // in a texture the GPU takes (one it does not is never uploaded, and no text shows).
        const atlas_packing packing = predict_packing(atlas, sizes);
        if (!packing.known) {
            return false;
        }
        if (!packing.placed) {
            mRefusal = std::format(
              "its {} alternate glyphs would not fit the font texture at this size",
              slots.size()
            );
            return false;
        }
        if (!packing.fits(maxTextureSize)) {
            mRefusal = std::format(
              "its {} alternate glyphs would make the font texture {} x {}, past the GPU's limit of {} a side",
              slots.size(),
              packing.width,
              packing.textureHeight,
              maxTextureSize
            );
            return false;
        }

        for (glyph_slot &slot : slots) {
            if (slot.width > 0 && slot.height > 0) {
                slot.rect = atlas.AddCustomRectFontGlyph(
                  font,
                  static_cast<ImWchar>(slot.codepoint),
                  slot.width,
                  slot.height,
                  slot.advance,
                  ImVec2(slot.left, slot.top)
                );
            }
        }
        mSlots = std::move(slots);
        mFont = font;
        mLigatures = &ligatures;
        return true;
    }

    void ligature_glyphs::draw(ImFontAtlas &atlas) {
        if (mFont == nullptr || mLigatures == nullptr || mSlots.empty()) {
            return;
        }
        stbtt_fontinfo info = {};
        if (!open_font(*mLigatures, info)) {
            return;
        }
        unsigned char *alpha = atlas.TexPixelsAlpha8;
        unsigned int *rgba = atlas.TexPixelsRGBA32;
        const int stride = atlas.TexWidth;
        std::vector<unsigned char> bitmap = {};
        for (const glyph_slot &slot : mSlots) {
            const ImFontAtlasCustomRect *rect = slot.rect >= 0 ? atlas.GetCustomRectByIndex(slot.rect) : nullptr;
            if (rect == nullptr || !rect->IsPacked()) {
                continue;
            }
            // The rectangle ImGui placed is what the glyph owns: nothing outside it is written, whatever the box.
            const int width = rect->Width;
            const int height = rect->Height;
            if (rect->X + width > atlas.TexWidth || rect->Y + height > atlas.TexHeight) {
                continue;
            }
            bitmap.assign(static_cast<usize>(width) * static_cast<usize>(height), 0);
            stbtt_MakeGlyphBitmap(&info, bitmap.data(), width, height, width, mRasterScale, mRasterScale, slot.glyph);
            for (int row = 0; row < height; ++row) {
                const usize target = static_cast<usize>(rect->Y + row) * static_cast<usize>(stride) + rect->X;
                const usize source = static_cast<usize>(row) * static_cast<usize>(width);
                for (int column = 0; column < width; ++column) {
                    const unsigned char coverage = bitmap[source + static_cast<usize>(column)];
                    // The same conversion GetTexDataAsRGBA32 makes from the alpha pixels.
                    if (alpha != nullptr) {
                        alpha[target + static_cast<usize>(column)] = coverage;
                    }
                    if (rgba != nullptr) {
                        rgba[target + static_cast<usize>(column)] = IM_COL32(255, 255, 255, coverage);
                    }
                }
            }
        }

        // AddCustomRectFontGlyph makes a quad as large as its rectangle; at a density above 1 the rectangle holds
        // raster pixels, so the quad is scaled back to font pixels as ImGui scales the glyphs it bakes.
        if (mDensity != 1.0f) {
            for (ImFontGlyph &glyph : mFont->Glyphs) {
                if (glyph.Codepoint < FIRST_PRIVATE_CODEPOINT) {
                    continue;
                }
                const usize index = glyph.Codepoint - FIRST_PRIVATE_CODEPOINT;
                if (index >= mSlots.size() || mSlots[index].codepoint != glyph.Codepoint || mSlots[index].rect < 0) {
                    continue;
                }
                const ImFontAtlasCustomRect *rect = atlas.GetCustomRectByIndex(mSlots[index].rect);
                glyph.X1 = glyph.X0 + static_cast<f32>(rect->Width) / mDensity;
                glyph.Y1 = glyph.Y0 + static_cast<f32>(rect->Height) / mDensity;
            }
        }

        // Alternates without ink (spacers): invisible glyphs that keep the cell.
        bool added = false;
        for (const glyph_slot &slot : mSlots) {
            if (slot.rect >= 0) {
                continue;
            }
            const ImWchar codepoint = static_cast<ImWchar>(slot.codepoint);
            mFont->AddGlyph(nullptr, codepoint, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, slot.advance);
            added = true;
        }
        if (added) {
            mFont->BuildLookupTable();
        }
    }
}
