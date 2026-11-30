#pragma once

#include "editor/kit/text/code_ligatures.h"

#include "conjure/core/types.h"

#include <span>
#include <string>
#include <vector>

// Getting the alternate glyphs of the code ligatures into ImGui 1.91.9b's font atlas
// (docs/design/04b_editor_widget_kit.md 3.16.2). ImGui bakes glyphs by character through the character map, and the
// alternates have none, so each alternate gets the private codepoint code_ligatures gave it and is reserved with
// ImFontAtlas::AddCustomRectFontGlyph before the atlas builds: its advance and its offset (the glyph's bearing, which
// may be negative, below ImGui's rounded ascent) in the font's pixels, computed exactly as ImGui's stb_truetype builder
// computes them for a glyph it bakes itself, so a shaped run measures and sits like the plain one. After Build() each
// is rasterised into its rectangle by glyph index with the stb_truetype that ImGui compiles from its own source tree
// (imstb_truetype.h, compiled once more as static functions in this module: no new dependency), into the atlas's alpha
// and, when present, RGBA pixels. An alternate without ink (a spacer) needs no pixels: it is added as an invisible
// glyph of the same advance. The fonts it serves are baked with OversampleH 1 and PixelSnapH (the mono roles), and a
// rasterizer density above 1 (a display whose framebuffer is larger than its window) rasterises at that density and
// scales the quads back, as ImGui does.
//
// The glyph boxes come from the font, which may be hostile, and ImGui asserts on a custom rectangle wider or taller
// than 0xFFFF and on one its builder could not place in the texture. So reserve() takes a font's alternates only when
// every box is at most MAX_ALTERNATE_EMS of the font's em and MAX_ALTERNATE_PIXELS on each side, and only when
// predict_packing, which runs ImGui's own packing (stb_rect_pack, compiled here as ImGui compiles it) over the atlas as
// it stands, says the build places every custom rectangle and every glyph in the texture ImGui will choose, and that
// the texture ImGui then allocates is no larger than the GPU takes (a texture past the GPU's limit is never uploaded,
// and the editor would show no text at all). Otherwise that font gets no alternates (its text draws plainly) and
// refusal() says why, for the caller to log. draw() copies no more than the rectangle ImGui placed. Private to
// conjure_editor_kit.

struct ImFont;
struct ImFontAtlas;

namespace conjure::editor::kit::text {

    /// <summary>
    /// The largest box, in ems of its font on each side, the kit bakes an alternate glyph in. A code font's ligature
    /// spans a few cells of about 0.6 em (the bundled Fira Code's widest alternate is 2.31 em wide, and none is
    /// 1.1 em tall), so a larger box is no ligature; the bound keeps every box at the editor's largest size (a 12 px
    /// role at kit scale 6 and rasterizer density 4 has a 288 px em) well inside the texture.
    /// </summary>
    inline constexpr i32 MAX_ALTERNATE_EMS = 4;

    /// <summary>
    /// The largest raster box, in pixels on each side, the kit bakes an alternate glyph in at any size: the widest
    /// texture ImGui 1.91.9b chooses for itself, far below the 0xFFFF its custom rectangles allow.
    /// </summary>
    inline constexpr i32 MAX_ALTERNATE_PIXELS = 4096;

    /// <summary>
    /// The tallest texture ImGui 1.91.9b's builder packs into (TEX_HEIGHT_MAX in imgui_draw.cpp): a glyph or a custom
    /// rectangle past it is not placed.
    /// </summary>
    inline constexpr i32 ATLAS_MAX_HEIGHT = 1024 * 32;

    /// <summary>
    /// The size of a custom rectangle to place, in texture pixels (both above 0, as ImGui requires), without ImGui's
    /// TexGlyphPadding.
    /// </summary>
    struct rectangle_size {
        i32 width = 0;
        i32 height = 0;
    };

    /// <summary>
    /// Where a custom rectangle lands in the texture (0, 0 when it is not placed).
    /// </summary>
    struct rectangle_place {
        i32 x = 0;
        i32 y = 0;
        bool placed = false;

        [[nodiscard]] bool operator==(const rectangle_place &) const = default;
    };

    /// <summary>
    /// What ImGui 1.91.9b's stb_truetype builder will do with an atlas (predict_packing).
    /// </summary>
    struct atlas_packing {
        std::vector<rectangle_place> rectangles = {};   // the atlas's custom rectangles, then the extra ones, in order
        i32 width = 0;                                  // the texture width ImGui chooses (TexWidth)
        i32 height = 0;                                 // the rows the rectangles and glyphs use (TexHeight unrounded)
        i32 textureHeight = 0;                          // the height ImGui allocates (TexHeight): the rows rounded up
                                                        // to a power of two, one row more with NoPowerOfTwoHeight
        bool known = false;                             // the build was foreseen (false: see predict_packing)
        bool placed = false;                            // every custom rectangle and every glyph is placed

        /// <summary>
        /// True when the build is foreseen, places everything, and the texture ImGui allocates for it is at most
        /// 'maxTextureSize' pixels on each side.
        /// </summary>
        [[nodiscard]] bool fits(u32 maxTextureSize) const noexcept {
            if (!known || !placed || width < 0 || textureHeight < 0) {
                return false;
            }
            return static_cast<u32>(width) <= maxTextureSize && static_cast<u32>(textureHeight) <= maxTextureSize;
        }
    };

    /// <summary>
    /// Runs the packing of ImGui 1.91.9b's stb_truetype builder (ImFontAtlasBuildWithStbTruetype, steps 1 to 6) over
    /// the atlas as it stands plus 'extra' custom rectangles appended after its own: the glyph list of every source,
    /// each glyph's box, the texture width from the surface (or TexDesiredWidth), then stb_rect_pack over the custom
    /// rectangles and each source's glyphs, all with ImGui's own code and inputs, so the places are the ones Build()
    /// gives. It first registers ImGui's own rectangles as Build() does (ImFontAtlasBuildInit), which is the only
    /// change to the atlas. Not known (and not placed) for an atlas without a font, one that builds with another
    /// builder, or one with a source ImGui would assert on (a font it cannot read, a reversed glyph range, a font
    /// outside the atlas).
    /// </summary>
    [[nodiscard]] atlas_packing predict_packing(ImFontAtlas &atlas, std::span<const rectangle_size> extra);

    /// <summary>
    /// The alternates of one baked font: reserve() before the atlas builds, draw() after.
    /// </summary>
    class ligature_glyphs {
        private:
            struct glyph_slot {
                i32 rect = -1;              // custom rectangle index; -1 for an alternate without ink
                u16 glyph = 0;
                char32_t codepoint = 0;
                i32 width = 0;              // raster pixels
                i32 height = 0;
                f32 left = 0.0f;            // the quad's offset from the pen, font pixels
                f32 top = 0.0f;
                f32 advance = 0.0f;         // font pixels
            };

            std::vector<glyph_slot> mSlots = {};
            std::string mRefusal = {};
            ImFont *mFont = nullptr;
            const code_ligatures *mLigatures = nullptr;
            f32 mRasterScale = 0.0f;        // stb_truetype scale at the raster density
            f32 mDensity = 1.0f;

        public:
            ligature_glyphs();
            ~ligature_glyphs();

            ligature_glyphs(const ligature_glyphs &) = delete;
            ligature_glyphs &operator=(const ligature_glyphs &) = delete;

            ligature_glyphs(ligature_glyphs &&) noexcept = default;
            ligature_glyphs &operator=(ligature_glyphs &&) noexcept = default;

        public:
            /// <summary>
            /// Reserves every alternate of 'ligatures' (which must outlive draw()) for 'font', which the atlas bakes
            /// from the same file at 'sizePixels' (ImGui's size: pixels from ascender to descender) and
            /// 'rasterizerDensity'. Before the atlas builds and after every font and every other custom rectangle is
            /// added, since predict_packing foresees the build from them. 'maxTextureSize' is the largest texture side
            /// the GPU takes (rhi::device_capabilities::maxTextureDimension2d). False, reserving nothing:
            /// - silently when the ligatures are not active, stb_truetype cannot read the font, or the atlas builds
            ///   with another builder than ImGui's stb_truetype one (predict_packing does not know it);
            /// - with refusal() saying why when an alternate's box is more than MAX_ALTERNATE_EMS ems or its raster
            ///   box more than MAX_ALTERNATE_PIXELS on a side, when the build would not place every custom
            ///   rectangle and every glyph with the alternates added, or when the texture ImGui would allocate for
            ///   them is more than 'maxTextureSize' on a side.
            /// </summary>
            [[nodiscard]] bool reserve(
              ImFontAtlas &atlas,
              ImFont *font,
              const code_ligatures &ligatures,
              f32 sizePixels,
              f32 rasterizerDensity,
              u32 maxTextureSize
            );

            /// <summary>
            /// Why the last reserve() turned the alternates off, as a clause the caller logs after naming the font
            /// ("its 155 alternate glyphs would not fit the font texture at this size"); empty when it reserved them
            /// or had nothing to say.
            /// </summary>
            [[nodiscard]] const std::string &refusal() const noexcept {
                return mRefusal;
            }

            /// <summary>
            /// After a successful Build(): rasterises the reserved alternates into the atlas pixels, each into no
            /// more than the rectangle ImGui placed, adds the ones without ink, and rebuilds the font's lookup tables.
            /// Nothing when nothing was reserved.
            /// </summary>
            void draw(ImFontAtlas &atlas);

            /// <summary>
            /// How many alternates reserve() took (with ink or without).
            /// </summary>
            [[nodiscard]] usize size() const noexcept {
                return mSlots.size();
            }
    };
}
