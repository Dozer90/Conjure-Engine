#pragma once

#include "editor/kit/text/accents.h"
#include "editor/kit/text/added_glyphs.h"
#include "editor/kit/text/code_ligatures.h"
#include "editor/kit/text/shaped_run_cache.h"

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The kit's typography (docs/design/04b_editor_widget_kit.md 3.16.2): the twelve type roles baked as ImGui fonts, their
// measurement and their drawing, the code-ligature pass of the mono roles included. This header is the contract
// between the kit core and the typography implementation: the painter, the kit's text_metrics and kit_context use
// exactly these declarations, and the implementation (typography.cpp and the text/ folder) owns the members.
//
// type_role is declared in the public conjure/editor/kit/tokens.h, because the painter and text_metrics, which modules
// use, take it; this header must not declare it again.
//
// Baking. rebuild() fills the current ImGui context's atlas (ImGui 1.91.9b bakes every size in advance):
// - Fonts[0] is the editor's UI font at fonts.size and the font tagged MONO_FONT_TAG its code font, as before the kit,
//   for the stock widgets of a legacy module panel drawn in COMPAT (ImGui's default font, and the font found by its
//   tag); they keep the theme's size (kit_font_size) and ignore the UI scale, as the global ImGui style those panels
//   are drawn with does (kit_context::apply_theme);
// - then one font per type role, in type_role order: the role's face (fonts.ui or fonts.mono, resolved as
//   resolve_theme_fonts says), its weight (400, 500 or 600 from the family's Regular, Medium and SemiBold files; a
//   missing weight falls back to Regular with one WARN), at its size times the kit's scale, kit_scale(fonts.size,
//   uiScale), which the kit's tokens use too (make_token_set). Sizes are CSS pixels per em, as the mockup gives them:
//   ImGui's size is the height from ascender to descender, so a role is baked at em x (ascender - descender) /
//   unitsPerEm (hhea), and its font's FontSize is that natural line height. ImGui 1.91.9b truncates a font's size to
//   whole pixels when it is added; the kit writes the exact size back before the atlas builds, so the em is exact (the
//   kit lays its text out itself and snaps text origins).
// - Glyphs: U+0020 to U+00FF, U+2026 and U+2192 (text/baked_characters.h); the mono roles are baked with OversampleH 1
//   and PixelSnapH, so every cell is a whole number of pixels wide, plus the private glyphs of the code ligatures.
// - ImGui's built-in ProggyClean is added only for a face without any usable file.
//
// Characters past the baked ones (text/added_glyphs.h). A role's font gets the other characters of Latin script, the
// everyday signs and the shapes of text/latin_characters.h when a text first uses them: measure(), fitting_length(),
// draw() and draw_edit() add what their text needs before they read an advance, so a width is never measured without
// the glyph that is drawn. They come from the role's own file, else from Inter in the role's weight, else from Fira
// Code; a character none of them has draws as '?'. A letter and the accents stored after it are drawn as the composed
// character, and an accent without one is placed on its letter (text/accents.h). A rebuild drops the added glyphs; the
// texts add them again. The font texture changes between two uploads, so its owner compares texture_revision(), and
// calls make_room() between frames, which keeps room for what the next frame may bring. The two fonts of the stock
// widgets draw through ImGui alone, so nothing adds their characters: add_stock_characters() does, for an editor with
// a legacy module panel.
//
// Ligatures. When the mono roles have a font file of their own and its calt feature passes code_ligatures' checks,
// draw() replays it for MONO, MONO_SMALL and LOG (while code_ligatures() is on, the codeLigatures user setting) through
// a cache of shaped runs keyed by role and text hash. measure() never shapes: every alternate keeps its cell's advance.
// The alternates stay baked under their private codepoints while code_ligatures() is off, so a literal private-use
// character an alternate is baked under draws as ImGui's fallback glyph (U+FFFD) either way, never as an alternate,
// in text that is not valid UTF-8 too (which draws plainly: such characters are found as ImGui decodes them). The
// alternates are reserved once every role's font is in the atlas (ligature_glyphs::reserve foresees the whole build);
// a role whose alternates are refused (too large a glyph, or a texture they would not fit) draws plainly, with one
// WARN per typography and font file however many roles and rebakes it hits.
//
// The texture limit. The atlas is one texture, and a GPU refuses a texture larger than its maxTextureDimension2d
// (16384 on D3D12 and many Vulkan GPUs): the renderer's ImGui backend would then have no font texture, and the editor
// would show no text at all. So every rebuild foresees the texture ImGui will allocate (text::predict_packing: its
// width, and its rows rounded up to a power of two unless the atlas has ImFontAtlasFlags_NoPowerOfTwoHeight) and gives
// way, in this order, until it fits 'maxTextureSize' on both sides, with one WARN per step and typography:
// 1. the code ligatures' alternates are refused (their roles draw plainly; the refusal WARN above names the size);
// 2. the rasterizer density drops a whole step at a time (4, 3, 2, then 1): the text keeps its layout and loses
//    sharpness on a display whose framebuffer is finer than its window;
// 3. the type's raster scale drops below its size (rasterizer densities 1/2, then 1/4, MIN_RASTERIZER_DENSITY): ImGui
//    rasterises the glyphs smaller and draws them at their size, so the text keeps its size and place (tokens.h: the
//    kit's text never parts from the sizes measured around it) and draws coarser;
// 4. if nothing fits even then, ImGui's built-in font serves every role (report().fellBack), as when the atlas does not
//    build.
// Kit scale 6, the largest, needs 2048 x 4096 at density 1 and 4096 x 32768 at density 4, with the alternates and
// without (3070 and 2313 rows; 23002 and 17034). So a 16384 GPU takes step 1 at most, except on a display of density 4
// at a kit scale above 5.8, where it lands on density 3; one that takes 4096, the least Vulkan guarantees, lands on
// density 1 at kit scale 6, and steps 3 and 4 need a smaller one. PAGE_TITLE and GROUP_CAPTION, the titles and group
// names of the settings windows (#492), are a fifth of those rows: the ten roles before them fitted 4096 x 16384 at
// density 4 and kit scale 6 without the alternates (13297 rows).
// The built atlas is checked as well (a builder other than ImGui's stb_truetype one is not foreseen), and a texture
// past the limit takes the next step from there.
//
// Drawing. 'pos' is the top-left corner of the role's line box (measure().y tall); the glyphs sit centred in it as CSS
// centres them (half the leading above), and the origin is snapped to whole pixels. draw() hands the source text,
// never the shaped cells, to ImGui's log when logging is on (LogRenderedText), so tests, copy and paste never see
// private codepoints; callers must not log it again.
//
// The chrome font (3.16.8, path 1). The atlas ends with the dock chrome's zero-ink font: the UI face (ImGui's built-in
// font only when the UI face has no usable file) at CHROME_FONT_SIZE times the kit's scale, baked with its space glyph
// alone. Once the atlas is built it holds CHROME_SPACER_COUNT spacer glyphs without ink, advancing 1, 2, 4 ... 128
// pixels, and CHROME_BLANK, its fallback and ellipsis glyph, without ink or advance: a panel's window name is spelt in
// spacers (the tab's width as the kit measured it) followed by "###<registry name>", and every text ImGui draws in this
// font (a tab label, a shrunk tab's ellipsis, the docking preview's tab) shows nothing. A rebuild by anyone else drops
// glyphs added by hand, so the dock chrome checks them every frame (ensure_chrome_glyphs).
//
// Main thread only. The fonts belong to the atlas they were baked into: font() gives nullptr once another ImGui context
// is current or someone else rebuilt that atlas. Every rebuild stamps the atlas (ImFontAtlas::UserData, a process-wide
// serial), so a rebuild by another typography is noticed even when ImGui's allocator hands the new fonts the old
// addresses.

struct ImDrawList;
struct ImFont;
struct ImFontAtlas;

namespace conjure::editor::kit {

    /// <summary>
    /// The largest rasterizer density rebuild() takes (a display's framebuffer scale).
    /// </summary>
    inline constexpr f32 MAX_RASTERIZER_DENSITY = 4.0f;

    /// <summary>
    /// The coarsest the roles are rasterised at, a quarter of their size, when the GPU's texture limit leaves no other
    /// way (see the header comment): past it, ImGui's built-in font serves.
    /// </summary>
    inline constexpr f32 MIN_RASTERIZER_DENSITY = 0.25f;

    /// <summary>
    /// The font texture's largest side when the caller names none: the RHI's default maxTextureDimension2d
    /// (rhi::device_capabilities), D3D12's limit, which the editor takes without a device (headless).
    /// </summary>
    inline constexpr u32 DEFAULT_MAX_TEXTURE_SIZE = 16384;

    /// <summary>
    /// The ImFontConfig::Name of the dock chrome's font in the atlas.
    /// </summary>
    inline constexpr std::string_view CHROME_FONT_TAG = "conjure-chrome";

    /// <summary>
    /// The chrome font's size at kit scale 1 (ImGui's size, ascender to descender): a dock tab bar is this plus twice
    /// the chrome's FramePadding.y, and ImGui caps a tab at 20 times it (240 px at 100 %).
    /// </summary>
    inline constexpr f32 CHROME_FONT_SIZE = 12.0f;

    /// <summary>
    /// The chrome font's spacer glyphs: CHROME_SPACER_COUNT codepoints from CHROME_SPACER_FIRST whose advances are 1,
    /// 2, 4 ... 128 pixels, so any width is spelt in a few of them.
    /// </summary>
    inline constexpr u32 CHROME_SPACER_FIRST = 0xE000;
    inline constexpr u32 CHROME_SPACER_COUNT = 8;

    /// <summary>
    /// The bytes of 'text' that end after its last whole word within the first 'fitting' bytes (the start that fits a
    /// width, fitting_length), without the spaces after it: "Max fixed steps per frame" at 17 gives "Max fixed steps".
    /// 'fitting' itself where not even the first word ends within it; the whole text where all of it fits. Words end at
    /// spaces. Pure.
    /// </summary>
    [[nodiscard]] usize whole_words_length(std::string_view text, usize fitting) noexcept;

    /// <summary>
    /// The chrome font's fallback and ellipsis glyph: no ink and no advance, so a character the font lacks and the
    /// ellipsis of a shrunk tab draw nothing.
    /// </summary>
    inline constexpr u32 CHROME_BLANK = CHROME_SPACER_FIRST + CHROME_SPACER_COUNT;

    /// <summary>
    /// The dock chrome's font in an atlas (the font named CHROME_FONT_TAG); nullptr when the atlas holds none.
    /// </summary>
    [[nodiscard]] ImFont *find_chrome_font(const ImFontAtlas &atlas) noexcept;

    /// <summary>
    /// Gives a built chrome font its spacer glyphs and CHROME_BLANK unless it has them (a rebuild drops glyphs added by
    /// hand), and makes CHROME_BLANK its fallback and ellipsis glyph. True when the font has them afterwards; false for
    /// a font whose atlas is not built.
    /// </summary>
    bool ensure_chrome_glyphs(ImFont &font);

    /// <summary>
    /// What the last rebuild did.
    /// </summary>
    struct typography_report {
        theme_fonts fonts = {};                                         // as resolved; "" for ImGui's built-in font
        std::filesystem::path uiFile = {};                              // empty: the built-in font
        std::filesystem::path monoFile = {};                            // empty: no code font of its own
        std::array<std::filesystem::path, TYPE_ROLE_COUNT> roleFiles = {};  // the file each role was baked from
        std::array<u16, TYPE_ROLE_COUNT> roleWeights = {};              // the weight each role got (400: fell back)
        std::array<f32, TYPE_ROLE_COUNT> roleSizes = {};                // ImGui sizes: pixels ascender to descender
        std::vector<u16> missingWeights = {};                           // weights that fell back to Regular
        text::ligature_state ligatures = text::ligature_state::NO_RULES;  // the code font's ligatures
        f32 scale = 1.0f;                                               // kit_scale(fonts.size, uiScale)
        f32 requestedDensity = 1.0f;                                    // the display's, clamped to 1 to 4
        f32 rasterizerDensity = 1.0f;                                   // the roles' raster: below the requested one
                                                                        // (below 1 too) only for the texture limit
        u32 maxTextureSize = DEFAULT_MAX_TEXTURE_SIZE;                  // the limit the atlas was fitted to
        math::uvec2 textureSize = math::uvec2(0);                       // the texture as it was built; it may grow
                                                                        // taller for added glyphs (make_room)
        bool monoTagged = false;                                        // a font tagged MONO_FONT_TAG is in the atlas
        bool chromeFont = false;                                        // the dock chrome's font is in the atlas
        bool fellBack = false;                                          // the atlas did not build or fit: built-in font
    };

    /// <summary>
    /// The baked fonts of the twelve type roles and how text is measured and drawn in them. Main thread only.
    /// </summary>
    class typography {
        private:
            struct role_font {
                ImFont *font = nullptr;
                f32 lineHeight = 0.0f;
                i32 atlasIndex = -1;            // its place in the atlas's font list, to notice a foreign rebuild
                bool shaped = false;            // the role's font carries the code ligatures' alternates
            };

            std::array<role_font, TYPE_ROLE_COUNT> mRoles = {};
            ImFontAtlas *mAtlas = nullptr;
            i32 mAtlasFonts = 0;                                // the atlas's font count after the last rebuild
            u64 mAtlasStamp = 0;                                // what the last rebuild wrote into the atlas
            std::unique_ptr<text::code_ligatures> mLigatures = nullptr;
            mutable text::shaped_run_cache mRuns;
            mutable text::shape_scratch mScratch = {};
            mutable std::string mEditCells = {};                // edit_cells()'s result, its memory kept
            mutable text::added_glyphs mAdded;                  // the glyphs added since the last rebuild
            mutable text::accented_text mAccented = {};         // the last text with accents apart, as it is drawn
            typography_report mReport = {};
            std::vector<std::string> mLogged = {};              // keys of the messages already logged once
            f32 mScale = 1.0f;
            u64 mBuilds = 0;
            bool mCodeLigatures = true;

        public:
            typography();
            ~typography();

            typography(const typography &) = delete;
            typography &operator=(const typography &) = delete;
            typography(typography &&) = delete;
            typography &operator=(typography &&) = delete;

        public:
            /// <summary>
            /// Bakes the roles for a theme's families and size at a UI scale from the font folders into the
            /// current ImGui context's atlas. Runs outside an ImGui frame (the atlas is locked inside one); outside its
            /// preconditions it does nothing (try_rebuild() says why). 'rasterizerDensity' is the display's framebuffer
            /// scale (ImGui's coordinates are window coordinates): glyphs are rasterised that much finer.
            /// 'maxTextureSize' is the largest texture side the GPU takes (the RHI device's maxTextureDimension2d; 0
            /// counts as DEFAULT_MAX_TEXTURE_SIZE): the atlas gives way until it fits (see the header comment).
            /// </summary>
            void rebuild(
              const theme &value,
              f32 uiScale,
              std::span<const std::filesystem::path> fontFolders,
              f32 rasterizerDensity = 1.0f,
              u32 maxTextureSize = DEFAULT_MAX_TEXTURE_SIZE
            );

            /// <summary>
            /// rebuild() that says when it could not run: INVALID_STATE without an ImGui context or atlas, while a
            /// frame is open or the atlas is locked. Otherwise it rebuilds (see the header comment); an atlas that does
            /// not build, or does not fit 'maxTextureSize' at any raster scale, falls back to ImGui's built-in font for
            /// every role with one WARN (report().fellBack), so the UI never goes blank.
            /// </summary>
            [[nodiscard]] core::result<void> try_rebuild(
              const theme &value,
              f32 uiScale,
              std::span<const std::filesystem::path> fontFolders,
              f32 rasterizerDensity = 1.0f,
              u32 maxTextureSize = DEFAULT_MAX_TEXTURE_SIZE
            );

            /// <summary>
            /// The baked font of a role; nullptr before the first rebuild, or once the atlas it lives in is not the
            /// current context's or was rebuilt by someone else.
            /// </summary>
            [[nodiscard]] ImFont *font(type_role role) const;

            /// <summary>
            /// Adds the glyphs a text needs to a role's font, as measuring or drawing it does: for a text someone else
            /// measures, ImGui's text edit. Nothing without fonts.
            /// </summary>
            void prepare(type_role role, std::string_view text) const;

            /// <summary>
            /// The size of a text in a role, in pixels: the advance width of its characters and the role's line
            /// height. Ligatures never change it (every replacement glyph keeps its cell). Zero without fonts.
            /// </summary>
            [[nodiscard]] math::vec2 measure(type_role role, std::string_view text) const;

            /// <summary>
            /// Draws a text in a role at 'pos' (snapped to whole pixels) in 'colour' (a packed ImGui colour). The mono
            /// roles draw their shaped glyphs. With 'clipWidth' above 0, a text wider than it is cut at a character
            /// boundary, or after a whole word (whole_words_length) with 'cut' WORDS, and ends in an ellipsis inside
            /// the width (the cut happens before shaping, so a sequence cut in two loses its ligature and half a
            /// ligature is never drawn). Nothing without the role's font.
            /// </summary>
            void draw(
              ImDrawList *drawList,
              type_role role,
              math::vec2 pos,
              u32 colour,
              std::string_view text,
              f32 clipWidth = 0.0f,
              text_cut cut = text_cut::CHARACTERS
            ) const;

            /// <summary>
            /// The role's line height in pixels: its own at the scale, or its font's natural one; 0 without fonts.
            /// </summary>
            [[nodiscard]] f32 line_height(type_role role) const noexcept;

            /// <summary>
            /// The advance of the role's '0' in pixels: a mono role's cell, so columns are counted in cells of the
            /// chosen code font rather than fixed pixels (3.16.2). 0 without fonts.
            /// </summary>
            [[nodiscard]] f32 cell_width(type_role role) const;

            /// <summary>
            /// The byte length of the longest start of 'text', in whole characters, whose advance fits 'width'. A
            /// letter and its accents count as one character.
            /// </summary>
            [[nodiscard]] usize fitting_length(type_role role, std::string_view text, f32 width) const;

            /// <summary>
            /// The cells draw() hands ImGui for a text in a role (one without accents stored apart: draw() composes
            /// them first): the shaped run when the role shapes and the rules change the text; for a role whose font
            /// holds the alternates, with code_ligatures() off, the text with every private-use character an alternate
            /// is baked under (code_ligatures::masked) as U+FFFD; the text itself otherwise. Valid until the next
            /// draw() or cells().
            /// </summary>
            [[nodiscard]] std::string_view cells(type_role role, std::string_view text) const;

            /// <summary>
            /// True when draw() replays the code ligatures for the role: a mono role whose font carries them, while
            /// code_ligatures() is on.
            /// </summary>
            [[nodiscard]] bool shapes(type_role role) const noexcept;

            /// <summary>
            /// The cells an edit being made draws for 'text' in a role with its caret at byte 'caret' (3.16.2: a
            /// ligature that holds the caret is drawn as plain characters while editing): cells(), except that the run
            /// of cells the rules changed that holds the caret (a changed cell just before or just after it, and the
            /// changed cells next to those) takes the text's own characters, a masked private-use character among them
            /// as U+FFFD. A caret past the text holds nothing. Valid until the next draw(), cells() or edit_cells();
            /// steady frames allocate nothing.
            /// </summary>
            [[nodiscard]] std::string_view edit_cells(type_role role, std::string_view text, usize caret) const;

            /// <summary>
            /// Draws an edit's text (edit_cells) at ImGui's text origin 'origin', unsnapped (ImGui's own text path
            /// places its glyphs from it), in 'colour', clipped to 'clip' as InputTextEx clips its line. Nothing
            /// without the role's font. Never logged: ImGui logs the edit's source text itself.
            /// </summary>
            void draw_edit(
              ImDrawList *drawList,
              type_role role,
              math::vec2 origin,
              u32 colour,
              std::string_view text,
              usize caret,
              const rect &clip
            ) const;

            /// <summary>
            /// Makes the font texture taller when little of it is free for added glyphs, up to the texture limit of
            /// the last rebuild (text::added_glyphs::make_room); true when it did. Between two frames; nothing inside
            /// one, or without fonts. One WARN when a character found no room in a texture at the limit.
            /// </summary>
            bool make_room();

            /// <summary>
            /// Gives the two fonts of ImGui's stock widgets every character the kit adds on demand, once per rebuild,
            /// growing the texture as they need. For an editor with a legacy module panel, whose texts nothing
            /// prepares. Between two frames; nothing inside one, or without fonts.
            /// </summary>
            void add_stock_characters();

            /// <summary>
            /// Counts the changes to the font texture after its build (glyphs added, the texture grown): when it
            /// moved since the last upload, the renderer's copy is out of date. It never goes back.
            /// </summary>
            [[nodiscard]] u64 texture_revision() const noexcept {
                return mAdded.revision();
            }

            /// <summary>
            /// The glyphs added since the last rebuild.
            /// </summary>
            [[nodiscard]] const text::added_glyphs &added() const noexcept {
                return mAdded;
            }

            /// <summary>
            /// The codeLigatures user setting (on by default): off draws the plain glyphs. Nothing is rebaked.
            /// </summary>
            void set_code_ligatures(bool enabled) noexcept {
                mCodeLigatures = enabled;
            }

            [[nodiscard]] bool code_ligatures() const noexcept {
                return mCodeLigatures;
            }

            /// <summary>
            /// The code font's ligature rules (nullptr when the mono roles have no font file of their own).
            /// </summary>
            [[nodiscard]] const text::code_ligatures *ligatures() const noexcept {
                return mLigatures.get();
            }

            /// <summary>
            /// The cache of shaped runs (its counters show whether steady frames shape anything).
            /// </summary>
            [[nodiscard]] const text::shaped_run_cache &runs() const noexcept {
                return mRuns;
            }

            /// <summary>
            /// True when the roles' fonts are usable now (font() of every role is not nullptr).
            /// </summary>
            [[nodiscard]] bool built() const;

            /// <summary>
            /// The scale of the last rebuild: kit_scale(fonts.size, uiScale), the one make_token_set gives the tokens.
            /// </summary>
            [[nodiscard]] f32 scale() const noexcept {
                return mScale;
            }

            [[nodiscard]] const typography_report &report() const noexcept {
                return mReport;
            }

            /// <summary>
            /// How many times the atlas was rebuilt.
            /// </summary>
            [[nodiscard]] u64 builds() const noexcept {
                return mBuilds;
            }

            /// <summary>
            /// Forgets the fonts (their atlas is gone); the next rebuild bakes afresh.
            /// </summary>
            void release() noexcept;

        private:
            [[nodiscard]] bool atlas_current() const;

            /// <summary>
            /// A text as it is drawn, its glyphs added: the text itself, or mAccented.text when it holds accents
            /// stored apart, whose left-over accents mAccented then holds. 'caret' is moved along with the text.
            /// Valid until the next call.
            /// </summary>
            [[nodiscard]] std::string_view readied(ImFont &font, std::string_view text, usize *caret = nullptr) const;

            /// <summary>
            /// Draws mAccented's accents over 'shown', the text readied() gave, from ImGui's text origin.
            /// </summary>
            void draw_accents(
              ImDrawList &drawList,
              ImFont &font,
              math::vec2 origin,
              u32 colour,
              std::string_view shown
            ) const;

            /// <summary>
            /// Logs 'message' (a WARN or an INFO) unless one with the same key was logged before; the key is the
            /// message itself when empty, so a message whose details change between rebakes (a size, a glyph) can
            /// still be logged once per font.
            /// </summary>
            void log_once(bool warning, std::string message, std::string key = {});
    };
}
