#pragma once

#include "conjure/text/font_document.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The font family a font document cooks to, and this build's text layout: one style, kerned, left to right, each
// character from the first family of the chain that has it, in lines that wrap at a width, and cut, ended with an
// ellipsis or shrunk when they do not fit (docs/design/19_ui_system.md 12.1.4, 12.1.5, 12.1.16, 12.2, 12.4). layout()
// turns a run into lines of positioned glyphs and measure() gives its box without them; both read a fixed-capacity
// cache, so a steady frame allocates nothing (22.2). The cooked payload is shared: a glyph pool face keeps a strong
// reference to it, so a hot reload that retires the payload never frees the bytes under a frame that still draws them;
// a laid-out run holds glyph ids and places in the chain only.
//
//   CONJURE_TRY_ASSIGN(const text::laid_out_text &laid, text::layout(cache, {.text = "Start", .style = style}));
//   for (const text::text_line &line : laid.lines) {
//       for (const text::positioned_glyph &glyph : laid.glyphs.subspan(line.firstGlyph, line.glyphCount)) {
//           const text::font_family &family = cache.family_at(style.family, glyph.family);
//           ... draw glyph.glyph of glyph.face at glyph.penX, line.baseline, at sizePx * laid.metrics.appliedScale ...
//       }
//   }

namespace conjure::text {

    namespace detail {
        struct font_family_data;
    }

    /// <summary>
    /// Vertical metrics of a family at one pixel size (12.1.4): the ascender above the baseline, the descender below
    /// it (negative), and the distance from one baseline to the next.
    /// </summary>
    struct line_metrics {
        f32 ascender = 0.0f;
        f32 descender = 0.0f;
        f32 lineHeight = 0.0f;

        [[nodiscard]] bool operator==(const line_metrics &) const noexcept = default;
    };

    /// <summary>
    /// The licence record a cooked family carries (12.1.10): what the export inspector reads and the notices print.
    /// Its strings view the family's payload: valid while the family, or a copy of it, is held.
    /// </summary>
    struct font_licence_record {
        font_licence_type type = font_licence_type::UNDECLARED;
        std::string_view copyright = {};
        std::string_view notice = {};
        std::string_view licenceText = {};      // the file 'licence.file' names, read at import
        std::string_view noticeText = {};       // the file 'licence.noticeFile' names, read at import
    };

    /// <summary>
    /// The glyph a chain of families draws a character with (font_family::find_in_chain).
    /// </summary>
    struct font_chain_glyph {
        u16 family = 0;     // its place in the chain: font_family::chain_family()'s index, 0 the family asked
        u16 glyph = 0;      // 0, the missing glyph of the family asked, when no family has the character
        font_face_style face = font_face_style::REGULAR;    // the face that has the glyph

        [[nodiscard]] bool operator==(const font_chain_glyph &) const noexcept = default;
    };

    /// <summary>
    /// A font document's cooked payload (asset type "conjure.text.font"): each face's font program, character
    /// map, advances and kerning, the regular face's line metrics, the document's render settings, and the families
    /// its 'fallback' list leads to. Read-only and shared; copies share one payload. The empty family is the tofu
    /// fallback: every character draws the missing-glyph box. A style the family has no face for answers as its regular
    /// face, which text of that style draws with; a glyph id belongs to the style it was asked with.
    /// </summary>
    class CONJURE_API font_family {
        private:
            std::shared_ptr<const detail::font_family_data> mData = {};

        public:
            font_family() = default;
            explicit font_family(std::shared_ptr<const detail::font_family_data> data) noexcept;

        public:
            /// <summary>
            /// The tofu family the asset system hands out while a font loads or after it failed (12.8).
            /// </summary>
            [[nodiscard]] static font_family create_fallback();

            /// <summary>
            /// True for the tofu family.
            /// </summary>
            [[nodiscard]] bool is_tofu() const noexcept;

            /// <summary>
            /// A number naming this payload, unique for the life of the process: a counter stamped when the payload is
            /// created, never derived from its address, so a reloaded payload that the allocator places where a freed
            /// one was still gets a new identity (the glyph pool and the layout cache key by it, and the pool keeps an
            /// old payload's glyphs until they age out). Equal for copies; 0 for the tofu family.
            /// </summary>
            [[nodiscard]] u64 identity() const noexcept;

            /// <summary>
            /// The font document this family was loaded from: whose pages a baked glyph of a fallback is in. The nil
            /// id for the tofu family.
            /// </summary>
            [[nodiscard]] assets::asset_id document() const noexcept;

            /// <summary>
            /// The document's render settings: its mode, its hinting and the pixel size below which a coverage glyph
            /// is rasterised at four subpixel phases.
            /// </summary>
            [[nodiscard]] font_render_mode mode() const noexcept;
            [[nodiscard]] font_hinting hinting() const noexcept;
            [[nodiscard]] u32 subpixel_below_px() const noexcept;

            /// <summary>
            /// True when the family has a face of its own for a style; false for the tofu family.
            /// </summary>
            [[nodiscard]] bool has_face(font_face_style style) const noexcept;

            /// <summary>
            /// The face text of a style draws with: that style's when the family has it, else the regular one. There
            /// is no synthetic bold or italic.
            /// </summary>
            [[nodiscard]] font_face_style face_of(font_face_style style) const noexcept;

            /// <summary>
            /// The regular face's line metrics at a pixel size (the em in pixels); every style of the family uses them.
            /// </summary>
            [[nodiscard]] line_metrics metrics_at(f32 sizePx) const noexcept;

            /// <summary>
            /// The glyph of a character; 0 (the missing glyph, drawn as tofu) when the face lacks it.
            /// </summary>
            [[nodiscard]] u16 glyph_for(
              char32_t character,
              font_face_style style = font_face_style::REGULAR
            ) const noexcept;

            /// <summary>
            /// A glyph's advance and a pair's kerning, in font units; units_per_em() scales them to pixels.
            /// </summary>
            [[nodiscard]] u16 advance(u16 glyph, font_face_style style = font_face_style::REGULAR) const noexcept;
            [[nodiscard]] i16 kerning(
              u16 left,
              u16 right,
              font_face_style style = font_face_style::REGULAR
            ) const noexcept;
            [[nodiscard]] u16 units_per_em(font_face_style style = font_face_style::REGULAR) const noexcept;

            /// <summary>
            /// A face's font program (the TrueType or OpenType bytes) the rasteriser reads; empty for tofu.
            /// </summary>
            [[nodiscard]] std::span<const std::byte> font_program(
              font_face_style style = font_face_style::REGULAR
            ) const noexcept;

            /// <summary>
            /// What the glyph pool may rasterise ahead for a DYNAMIC family whose document asks for it
            /// ('render.dynamic.prewarm'): the characters of its glyph list, and the sizes the project draws them at,
            /// in pixels at scale 1. Both ascending; both empty for every other family.
            /// </summary>
            [[nodiscard]] std::span<const char32_t> prewarm_characters() const noexcept;
            [[nodiscard]] std::span<const f32> prewarm_sizes() const noexcept;

            /// <summary>
            /// The effective chain (12.1.16): this family, then the families its 'fallback' list leads to, depth first
            /// and each once; a fallback that failed to load is left out. chain_size() is at least 1 and
            /// chain_family(0) is this family; 'index' is below chain_size() (asserted).
            /// </summary>
            [[nodiscard]] usize chain_size() const noexcept;
            [[nodiscard]] const font_family &chain_family(usize index) const noexcept;

            /// <summary>
            /// The first family of the chain whose face for a style has the character. A baked family has only the
            /// characters its import baked.
            /// </summary>
            [[nodiscard]] font_chain_glyph find_in_chain(
              char32_t character,
              font_face_style style = font_face_style::REGULAR
            ) const noexcept;

            /// <summary>
            /// The document's licence record (12.1.10); UNDECLARED and empty for tofu.
            /// </summary>
            [[nodiscard]] font_licence_record licence() const noexcept;

            /// <summary>
            /// The shared payload, for the glyph pool's strong reference.
            /// </summary>
            [[nodiscard]] const std::shared_ptr<const detail::font_family_data> &data() const noexcept;
    };

    /// <summary>
    /// A reference to a font document.
    /// </summary>
    using font_ref = assets::asset_ref<font_family>;

    /// <summary>
    /// How a run is set: its family, its size and its style (12.2). Later waves add tracking and features. A family of
    /// the chain without a face of the style draws its characters with its regular one.
    /// </summary>
    struct text_style {
        font_family family = {};
        f32 sizePx = 16.0f;
        font_face_style face = font_face_style::REGULAR;
    };

    /// <summary>
    /// What becomes of text that is larger than its limits (12.2): cut at the last glyph that fits, cut and ended with
    /// an ellipsis, or set smaller, down to layout_request::minScale, and cut only when that is still too large.
    /// </summary>
    enum class overflow_mode : u8 {
        CLIP,
        ELLIPSIS,
        SHRINK
    };

    /// <summary>
    /// What layout() and measure() set: text in one style, UTF-8 in char storage as the UI store holds it (validated).
    /// Every "\n", "\r\n" and "\r" ends a line. While 'unbounded' is set nothing limits a line's width; without it no
    /// line is wider than 'wrapWidth' pixels (to a 64th of one, for the rounding of the caller's sums), and 0 is no
    /// room at all: no glyph fits. With 'wrap' a longer line
    /// continues on the next one, broken after a space, after a hyphen inside a word or beside a CJK character, or
    /// inside a word that is wider than a line. Without it, and on the last line 'maxLines' allows, 'overflow' says
    /// what happens to the text that does not fit.
    /// </summary>
    struct layout_request {
        std::string_view text = {};
        text_style style = {};
        bool unbounded = true;
        f32 wrapWidth = 0.0f;       // pixels; only without 'unbounded'
        bool wrap = true;
        overflow_mode overflow = overflow_mode::CLIP;
        u16 maxLines = 0;           // 0 for any number
        f32 minScale = 0.75f;       // above 0, up to 1: the least SHRINK sets the text at
    };

    /// <summary>
    /// A laid-out glyph: its id, its pen position on its line (pixels from the line's start, kerning applied), the
    /// byte offset of the character it came from, the family it is a glyph of (layout_cache::family_at's index, 0 the
    /// run's own) and that family's face. Glyph 0 is the missing glyph of the run's own family. An ellipsis comes from
    /// the first character it stands for. A line end has no glyph, nor has a space a line has no room for.
    /// </summary>
    struct positioned_glyph {
        u16 glyph = 0;
        f32 penX = 0.0f;
        u32 cluster = 0;
        u16 family = 0;
        font_face_style face = font_face_style::REGULAR;
    };

    /// <summary>
    /// One line of a run: its glyphs, its width to the last advance (without the spaces it was wrapped after) and its
    /// baseline from the run's top. Every line starts at 0; aligning them is the caller's.
    /// </summary>
    struct text_line {
        u32 firstGlyph = 0;
        u32 glyphCount = 0;
        f32 width = 0.0f;
        f32 baseline = 0.0f;
    };

    /// <summary>
    /// A run's box: its size (the widest line's width, and a line's height for each line), the first line's baseline
    /// from the top, the number of lines (1 for an empty text), the part of the style's size SHRINK set it at, and
    /// whether text was left out. The heights and the baselines are the run's own family's, whichever families draw it.
    /// </summary>
    struct text_metrics {
        math::vec2 size = math::vec2(0.0f);
        f32 baseline = 0.0f;
        u16 lineCount = 1;
        f32 appliedScale = 1.0f;
        bool truncated = false;
    };

    /// <summary>
    /// A run's glyphs in line order, its lines and its box, owned by the cache: valid until the next layout() or
    /// measure() on that cache.
    /// </summary>
    struct laid_out_text {
        std::span<const positioned_glyph> glyphs = {};
        std::span<const text_line> lines = {};
        text_metrics metrics = {};
    };

    /// <summary>
    /// Default capacity of a layout cache, in runs.
    /// </summary>
    inline constexpr u32 DEFAULT_LAYOUT_CACHE_ENTRIES = 1024;

    /// <summary>
    /// The runs laid out recently, keyed by text, family identity, style, size and limits: a fixed number of
    /// entries reused least recently used first, so eviction allocates nothing once each entry has held its longest
    /// run. A fallback that reloads reloads the families that list it, so their identities change and their runs are
    /// laid out again. Main thread only. A moved-from cache may only be assigned to or destroyed.
    /// </summary>
    class CONJURE_API layout_cache {
        private:
            static constexpr u32 NO_ENTRY = std::numeric_limits<u32>::max();

            // Defined here, not in the .cpp, so the vector below has a complete element type for its initialiser.
            struct entry {
                std::string text = {};
                std::vector<positioned_glyph> glyphs = {};
                std::vector<text_line> lines = {};
                text_metrics metrics = {};
                u64 key = 0;
                u64 family = 0;
                u32 sizeBits = 0;
                u32 wrapWidthBits = 0;
                u32 minScaleBits = 0;
                u32 optionBits = 0;
                font_face_style face = font_face_style::REGULAR;
                u32 bucketNext = NO_ENTRY;
                u32 newer = NO_ENTRY;
                u32 older = NO_ENTRY;
            };

            // How set_line() ended a line.
            struct line_end {
                f32 width = 0.0f;
                usize contentEnd = 0;       // the offset of the first character that is not on the line
                bool cut = false;           // text up to the line end was left out
                bool brokeWord = false;     // the next line starts inside a word wider than a line
                bool more = false;          // another line follows
            };

            // A character no family of a chain had, which the log names.
            struct missing_character {
                u64 family = 0;
                char32_t character = 0;

                [[nodiscard]] bool operator==(const missing_character &) const noexcept = default;
            };

            std::vector<entry> mEntries = {};
            std::vector<u32> mBuckets = {};     // hash index: the first entry of each chain
            u32 mUsed = 0;                      // entries holding a run
            u32 mNewest = 0;                    // the recency list's ends (entry indices)
            u32 mOldest = 0;
            font_family mGlobalFallback = {};   // the tofu family for none
            u64 mMissingCharacters = 0;
            std::vector<missing_character> mReported = {};

        public:
            explicit layout_cache(u32 entryCapacity = DEFAULT_LAYOUT_CACHE_ENTRIES);
            ~layout_cache();
            layout_cache(layout_cache &&) noexcept;
            layout_cache &operator=(layout_cache &&) noexcept;

        public:
            /// <summary>
            /// The number of runs the cache holds at most (at least 1).
            /// </summary>
            [[nodiscard]] u32 capacity() const noexcept;

            /// <summary>
            /// Forgets every run (after a font reload, for one).
            /// </summary>
            void clear() noexcept;

            /// <summary>
            /// The family that ends every chain (the engine font while the project setting `ui.engine_font_fallback` is
            /// on, 12.1.16): it draws the characters a run's own chain lacks. The tofu family means none, the default.
            /// Another family forgets every run, so the caller measures its text again. Text of the tofu family itself
            /// stays tofu.
            /// </summary>
            void set_global_fallback(const font_family &family) noexcept;

            /// <summary>
            /// The family a glyph of a run is drawn with: positioned_glyph::family's place in the chain of the run's
            /// 'family', or past its end the global fallback. Valid while 'family' and the global fallback are.
            /// </summary>
            [[nodiscard]] const font_family &family_at(const font_family &family, u16 index) const noexcept;

            /// <summary>
            /// How many characters no family had, over every run laid out so far; a run that is found in the cache
            /// counts no more. Outside a Distribution build each such character is a warning, once for a family, in the
            /// log (TEXT_CHARACTER_MISSING).
            /// </summary>
            [[nodiscard]] u64 missing_characters() const noexcept;

            /// <summary>
            /// Lays out a run. Fails with INVALID_ARGUMENT on text that is not UTF-8, a size outside 1 to 4096 pixels,
            /// a wrapWidth that is negative or not finite, or other than 0 beside 'unbounded', and a minScale that is
            /// not above 0 and up to 1. A tofu family lays out tofu boxes of the em's width.
            /// </summary>
            [[nodiscard]] core::result<laid_out_text> layout(const layout_request &request);

            /// <summary>
            /// A run's box without its glyphs (the same cache entry layout() fills). Errors as layout().
            /// </summary>
            [[nodiscard]] core::result<text_metrics> measure(const layout_request &request);

        private:
            [[nodiscard]] font_chain_glyph find_glyph(
              const font_family &family,
              char32_t character,
              font_face_style style
            ) const noexcept;
            // Sets the text's lines at a size into the entry, its metrics included; true when all of it fits and no
            // word is broken.
            [[nodiscard]] bool set_lines(entry &run, const layout_request &request, f32 sizePx) const;

            // Sets the line that starts at 'offset' and moves 'offset' to the next line's start.
            [[nodiscard]] line_end set_line(
              entry &run,
              const layout_request &request,
              f32 sizePx,
              bool wraps,
              usize &offset
            ) const;

            // Ends the line whose glyphs start at 'firstGlyph' with an ellipsis, in place of the glyphs it needs the
            // room of; a line with no room for one, or a font without one, stays cut.
            void add_ellipsis(
              entry &run,
              const layout_request &request,
              f32 sizePx,
              usize firstGlyph,
              line_end &line
            ) const;
            void report_missing(const font_family &family, char32_t character, std::string_view text);
            void unlink_recent(u32 index) noexcept;
            void link_newest(u32 index) noexcept;
    };

    /// <summary>
    /// The free forms the UI code calls (12.2): cache.layout(request) and cache.measure(request).
    /// </summary>
    [[nodiscard]] inline core::result<laid_out_text> layout(layout_cache &cache, const layout_request &request) {
        return cache.layout(request);
    }

    [[nodiscard]] inline core::result<text_metrics> measure(layout_cache &cache, const layout_request &request) {
        return cache.measure(request);
    }
}

CONJURE_DECLARE_ASSET_TYPE(conjure::text::font_family, "conjure.text.font");
