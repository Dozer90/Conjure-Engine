#include "font_family_data.h"

#include "conjure/text/log_category.h"
#include "conjure/text/text_layout.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <utility>

// The layout cache (text_layout.h): one style, one code point per glyph, kerning between neighbours of one face. Pen
// positions are summed in font units (integers) and scaled once per glyph, exactly (layout_to_pixels), so a long line
// collects no rounding and one that fills its box to the pixel fits it; a stretch of glyphs of another face has its own
// em, so it starts counting again from where the last ended.
//
// Lines are filled greedily: a line takes glyphs until one with ink does not fit, then goes back to the last place it
// may break at. Spaces that do not fit before a break hang: they get no glyph and push nothing to the next line.
// Advances are linear in the size, so a smaller size fits whatever a larger one does, and SHRINK searches the sizes by
// halves. It steps by a quarter pixel, the glyph pool's own step, so no shrunken size is rounded again there.
//
// The entries are a fixed array linked twice: a hash index (a chain per bucket) and a recency list (newest to oldest).
// A miss takes an unused entry or the oldest one; the entry keeps its text and glyph storage, so a run no longer than
// what the entry held before allocates nothing.

namespace conjure::text {

    namespace {

        constexpr u32 LAYOUT_CACHE_NONE = std::numeric_limits<u32>::max();
        constexpr f32 LAYOUT_MIN_SIZE_PX = 1.0f;
        constexpr f32 LAYOUT_MAX_SIZE_PX = 4096.0f;

        // How far past its width a line may end. A box's width comes from sums and products of f32 values, so it may be
        // a hair less than the text it was made for; a 64th of a pixel shows nowhere.
        constexpr f64 LAYOUT_WIDTH_SLACK_PX = 1.0 / 64.0;

        // The most missing characters a cache names in the log: chat in a script no font has would fill it.
        constexpr usize LAYOUT_MAX_REPORTS = 256;

        // Font units in pixels. Multiplied before it is divided, in f64: at 16 px, three ems of a font of 1,000 units
        // an em end at 48 px, not a rounding of 16 / 1000 past it.
        [[nodiscard]] f64 layout_to_pixels(i64 units, f32 sizePx, u16 unitsPerEm) noexcept {
            return static_cast<f64>(units) * static_cast<f64>(sizePx) / static_cast<f64>(unitsPerEm);
        }

        // True when a line of the request may end at 'endPx'. A width of 0 is no room.
        [[nodiscard]] bool layout_fits(const layout_request &request, f64 endPx) noexcept {
            return request.unbounded ||
              (request.wrapWidth > 0.0f && endPx <= static_cast<f64>(request.wrapWidth) + LAYOUT_WIDTH_SLACK_PX);
        }

        // The request's flags, its overflow and its line limit in one number, for the key. 'wrap' means nothing without
        // a width, and layout_min_scale() nothing without SHRINK: requests that differ only there share an entry, as a
        // label's measure and its paint do.
        [[nodiscard]] u32 layout_option_bits(const layout_request &request) noexcept {
            return static_cast<u32>(request.maxLines) | (static_cast<u32>(request.overflow) << 16u) |
              (request.unbounded ? 1u << 24u : 0u) | (request.wrap && !request.unbounded ? 1u << 25u : 0u);
        }

        [[nodiscard]] f32 layout_min_scale(const layout_request &request) noexcept {
            return request.overflow == overflow_mode::SHRINK && !request.unbounded ? request.minScale : 1.0f;
        }

        [[nodiscard]] u64 layout_cache_key(const layout_request &request) noexcept {
            u64 hash = core::hash::fnv1a64(request.text);
            hash = core::hash::combine(hash, request.style.family.identity());
            hash = core::hash::combine(hash, std::bit_cast<u32>(request.style.sizePx));
            hash = core::hash::combine(hash, static_cast<u64>(request.style.face));
            hash = core::hash::combine(hash, std::bit_cast<u32>(request.wrapWidth));
            hash = core::hash::combine(hash, std::bit_cast<u32>(layout_min_scale(request)));
            return core::hash::combine(hash, layout_option_bits(request));
        }

        // The code point at 'offset' of valid UTF-8 and the number of bytes it takes.
        [[nodiscard]] char32_t layout_decode_utf8(std::string_view text, usize offset, usize &outLength) noexcept {
            const u32 lead = static_cast<u8>(text[offset]);
            if (lead < 0x80u) {
                outLength = 1;
                return static_cast<char32_t>(lead);
            }
            usize length = 4;
            u32 value = lead & 0x07u;
            if (lead < 0xE0u) {
                length = 2;
                value = lead & 0x1Fu;
            } else if (lead < 0xF0u) {
                length = 3;
                value = lead & 0x0Fu;
            }
            for (usize index = 1; index < length; ++index) {
                value = (value << 6) | (static_cast<u8>(text[offset + index]) & 0x3Fu);
            }
            outLength = length;
            return static_cast<char32_t>(value);
        }

        // The characters no line starts with after an ideograph or a hyphen: closing punctuation, marks that belong to
        // the character before them, and the small kana.
        constexpr std::u32string_view LAYOUT_NO_LINE_START =
          U"!%),.:;?]}\u00BB\u2019\u201D\u2026\u3001\u3002\u3005\u3009\u300B\u300D\u300F\u3011\u3015\u3099\u309A"
          U"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u3095\u3096\u30FB\u30FC"
          U"\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7\u30EE\u30F5\u30F6"
          U"\uFF01\uFF05\uFF09\uFF0C\uFF0E\uFF1A\uFF1B\uFF1F\uFF3D\uFF5D";

        // The opening punctuation no line ends with.
        constexpr std::u32string_view LAYOUT_NO_LINE_END =
          U"([{\u00AB\u2018\u201C\u3008\u300A\u300C\u300E\u3010\u3014\uFF08\uFF3B\uFF5B";

        [[nodiscard]] bool layout_is_line_end(char32_t character) noexcept {
            return character == U'\n' || character == U'\r';
        }

        // A space a line may break after; the no-break spaces (U+00A0, U+2007, U+202F) are not.
        [[nodiscard]] bool layout_is_space(char32_t character) noexcept {
            return character == U' ' || character == U'\t' || character == U'\u3000' ||
              (character >= U'\u2000' && character <= U'\u200A' && character != U'\u2007');
        }

        [[nodiscard]] bool layout_is_hyphen(char32_t character) noexcept {
            return character == U'-' || character == U'\u2010';
        }

        // The CJK characters: from the radicals to the unified ideographs (with the kana between them), Hangul
        // syllables, the compatibility ideographs, the full-width forms and the supplementary ideographs.
        [[nodiscard]] bool layout_is_cjk(char32_t character) noexcept {
            const u32 code = static_cast<u32>(character);
            return (code >= 0x2E80u && code <= 0x9FFFu) || (code >= 0xAC00u && code <= 0xD7A3u) ||
              (code >= 0xF900u && code <= 0xFAFFu) || (code >= 0xFF01u && code <= 0xFF60u) ||
              (code >= 0x20000u && code <= 0x3FFFFu);
        }

        // True when a line may end after 'left' and the next start with 'right' (12.2). 'beforeLeft' is 0 when 'left'
        // starts its line: a hyphen breaks inside a word only, not before a number and not in "--".
        [[nodiscard]] bool layout_may_break(char32_t beforeLeft, char32_t left, char32_t right) noexcept {
            if (layout_is_space(left) || layout_is_space(right)) {
                return layout_is_space(left) && !layout_is_space(right);
            }
            const bool joined = LAYOUT_NO_LINE_START.find(right) != std::u32string_view::npos ||
              LAYOUT_NO_LINE_END.find(left) != std::u32string_view::npos || layout_is_hyphen(right) ||
              (right >= U'\u0300' && right <= U'\u036F');
            if (joined) {
                return false;
            }
            if (layout_is_hyphen(left)) {
                const bool insideWord =
                  beforeLeft != 0 && !layout_is_space(beforeLeft) && !layout_is_hyphen(beforeLeft);
                return insideWord && !(right >= U'0' && right <= U'9');
            }
            return layout_is_cjk(left) || layout_is_cjk(right);
        }

        // True when the text has a character to draw besides spaces and line ends.
        [[nodiscard]] bool layout_has_ink(std::string_view text) noexcept {
            usize offset = 0;
            while (offset < text.size()) {
                usize length = 0;
                const char32_t character = layout_decode_utf8(text, offset, length);
                if (!layout_is_space(character) && !layout_is_line_end(character)) {
                    return true;
                }
                offset += length;
            }
            return false;
        }

        // A glyph's advance in pixels.
        [[nodiscard]] f64 layout_advance_px(
          const font_family &family,
          u16 glyph,
          font_face_style face,
          f32 sizePx
        ) noexcept {
            return layout_to_pixels(family.advance(glyph, face), sizePx, family.units_per_em(face));
        }
    }

    layout_cache::layout_cache(u32 entryCapacity) {
        const u32 capacity = entryCapacity == 0 ? 1 : entryCapacity;
        mEntries.resize(capacity);
        mBuckets.assign(std::bit_ceil(static_cast<usize>(capacity) * 2), LAYOUT_CACHE_NONE);
        mNewest = LAYOUT_CACHE_NONE;
        mOldest = LAYOUT_CACHE_NONE;
    }

    layout_cache::~layout_cache() = default;

    layout_cache::layout_cache(layout_cache &&) noexcept = default;

    layout_cache &layout_cache::operator=(layout_cache &&) noexcept = default;

    u32 layout_cache::capacity() const noexcept {
        return static_cast<u32>(mEntries.size());
    }

    void layout_cache::clear() noexcept {
        for (entry &cached : mEntries) {
            cached.bucketNext = LAYOUT_CACHE_NONE;
            cached.newer = LAYOUT_CACHE_NONE;
            cached.older = LAYOUT_CACHE_NONE;
        }
        std::fill(mBuckets.begin(), mBuckets.end(), LAYOUT_CACHE_NONE);
        mUsed = 0;
        mNewest = LAYOUT_CACHE_NONE;
        mOldest = LAYOUT_CACHE_NONE;
    }

    void layout_cache::set_global_fallback(const font_family &family) noexcept {
        if (family.identity() != mGlobalFallback.identity()) {
            clear();
        }
        mGlobalFallback = family;
    }

    const font_family &layout_cache::family_at(const font_family &family, u16 index) const noexcept {
        return index < family.chain_size() ? family.chain_family(index) : mGlobalFallback;
    }

    u64 layout_cache::missing_characters() const noexcept {
        return mMissingCharacters;
    }

    core::result<text_metrics> layout_cache::measure(const layout_request &request) {
        core::result<laid_out_text> laid = layout(request);
        if (!laid.has_value()) {
            return std::move(laid).get_error();
        }
        return laid.value().metrics;
    }

    core::result<laid_out_text> layout_cache::layout(const layout_request &request) {
        const f32 sizePx = request.style.sizePx;
        if (!std::isfinite(sizePx) || sizePx < LAYOUT_MIN_SIZE_PX || sizePx > LAYOUT_MAX_SIZE_PX) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("text size {} px is outside 1 to 4096", sizePx)
            );
        }
        if (!std::isfinite(request.wrapWidth) || request.wrapWidth < 0.0f) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("wrap width {} px is not a finite width of 0 or more", request.wrapWidth)
            );
        }
        if (request.unbounded && request.wrapWidth > 0.0f) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("the text has a wrap width of {} px and is unbounded; clear one of them", request.wrapWidth)
            );
        }
        if (!(request.minScale > 0.0f && request.minScale <= 1.0f)) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("minimum scale {} is not above 0 and up to 1", request.minScale)
            );
        }
        if (request.text.size() > std::numeric_limits<u32>::max() || !core::str::is_valid_utf8(request.text)) {
            return core::error(core::error_code::INVALID_ARGUMENT, "text to lay out is not UTF-8");
        }

        const u64 key = layout_cache_key(request);
        const u64 family = request.style.family.identity();
        const u32 sizeBits = std::bit_cast<u32>(sizePx);
        const u32 wrapWidthBits = std::bit_cast<u32>(request.wrapWidth);
        const u32 minScaleBits = std::bit_cast<u32>(layout_min_scale(request));
        const u32 optionBits = layout_option_bits(request);
        const usize bucket = static_cast<usize>(key) & (mBuckets.size() - 1);
        for (u32 index = mBuckets[bucket]; index != LAYOUT_CACHE_NONE; index = mEntries[index].bucketNext) {
            entry &cached = mEntries[index];
            const bool same = cached.key == key && cached.family == family && cached.sizeBits == sizeBits &&
              cached.face == request.style.face && cached.wrapWidthBits == wrapWidthBits &&
              cached.minScaleBits == minScaleBits && cached.optionBits == optionBits && cached.text == request.text;
            if (same) {
                unlink_recent(index);
                link_newest(index);
                return laid_out_text{cached.glyphs, cached.lines, cached.metrics};
            }
        }

        // Take an unused entry, or the oldest out of its chain and the recency list.
        u32 index = mUsed;
        if (mUsed < mEntries.size()) {
            ++mUsed;
        } else {
            index = mOldest;
            unlink_recent(index);
            const usize oldBucket = static_cast<usize>(mEntries[index].key) & (mBuckets.size() - 1);
            u32 *link = &mBuckets[oldBucket];
            while (*link != index) {
                link = &mEntries[*link].bucketNext;
            }
            *link = mEntries[index].bucketNext;
        }
        entry &cached = mEntries[index];
        cached.key = key;
        cached.family = family;
        cached.sizeBits = sizeBits;
        cached.wrapWidthBits = wrapWidthBits;
        cached.minScaleBits = minScaleBits;
        cached.optionBits = optionBits;
        cached.face = request.style.face;
        cached.text.assign(request.text);
        cached.bucketNext = mBuckets[bucket];
        mBuckets[bucket] = index;
        link_newest(index);

        f32 drawnPx = sizePx;
        const bool fits = set_lines(cached, request, drawnPx);
        if (!fits && request.overflow == overflow_mode::SHRINK && !request.unbounded) {
            // The quarter-pixel sizes below the style's, from the least one allowed. The tolerance keeps a product that
            // rounds just above a quarter on it.
            const f32 leastPx = std::max(sizePx * request.minScale, LAYOUT_MIN_SIZE_PX);
            i32 low = static_cast<i32>(std::ceil(leastPx * 4.0f - 0.001f));
            i32 high = static_cast<i32>(std::ceil(sizePx * 4.0f)) - 1;
            if (low <= high) {
                i32 best = low;
                while (low <= high) {
                    const i32 middle = low + (high - low) / 2;
                    if (set_lines(cached, request, static_cast<f32>(middle) * 0.25f)) {
                        best = middle;
                        low = middle + 1;
                    } else {
                        high = middle - 1;
                    }
                }
                drawnPx = static_cast<f32>(best) * 0.25f;
                static_cast<void>(set_lines(cached, request, drawnPx));
            }
        }
        cached.metrics.appliedScale = drawnPx / sizePx;

        const font_family &own = request.style.family;
        if (!own.is_tofu()) {
            for (const positioned_glyph &glyph : cached.glyphs) {
                if (glyph.glyph == 0) {
                    usize length = 0;
                    const char32_t character = layout_decode_utf8(request.text, glyph.cluster, length);
                    report_missing(own, character, request.text.substr(glyph.cluster, length));
                }
            }
        }
        return laid_out_text{cached.glyphs, cached.lines, cached.metrics};
    }

    bool layout_cache::set_lines(entry &run, const layout_request &request, f32 sizePx) const {
        constexpr usize MOST_LINES = std::numeric_limits<u16>::max();
        const line_metrics lineMetrics = request.style.family.metrics_at(sizePx);
        const usize maxLines = request.maxLines == 0 ? MOST_LINES : request.maxLines;
        run.glyphs.clear();
        run.lines.clear();
        run.metrics = {};
        bool brokeWord = false;
        usize offset = 0;
        bool more = true;       // an empty text has one empty line
        while (more && run.lines.size() < maxLines) {
            const usize firstGlyph = run.glyphs.size();
            const bool last = run.lines.size() + 1 == maxLines;
            line_end line = set_line(run, request, sizePx, request.wrap && !last, offset);
            more = line.more;
            const bool leavesText = line.cut || (last && more && layout_has_ink(request.text.substr(offset)));
            if (leavesText && request.overflow == overflow_mode::ELLIPSIS) {
                add_ellipsis(run, request, sizePx, firstGlyph, line);
            }
            run.metrics.truncated = run.metrics.truncated || leavesText;
            run.metrics.size.x = std::max(run.metrics.size.x, line.width);
            brokeWord = brokeWord || line.brokeWord;
            run.lines.push_back({
              .firstGlyph = static_cast<u32>(firstGlyph),
              .glyphCount = static_cast<u32>(run.glyphs.size() - firstGlyph),
              .width = line.width,
              .baseline = lineMetrics.ascender + static_cast<f32>(run.lines.size()) * lineMetrics.lineHeight,
            });
        }
        run.metrics.size.y = static_cast<f32>(run.lines.size()) * lineMetrics.lineHeight;
        run.metrics.baseline = lineMetrics.ascender;
        run.metrics.lineCount = static_cast<u16>(run.lines.size());
        return !run.metrics.truncated && !brokeWord;
    }

    layout_cache::line_end layout_cache::set_line(
      entry &run,
      const layout_request &request,
      f32 sizePx,
      bool wraps,
      usize &offset
    ) const {
        const font_family &own = request.style.family;
        const std::string_view text = request.text;
        const usize firstGlyph = run.glyphs.size();
        line_end line = {};

        // The last place the line may break at.
        bool breaks = false;
        usize breakGlyphs = 0;
        usize breakOffset = 0;
        f64 breakWidth = 0.0;

        font_chain_glyph previous = {};
        const font_family *face = &own;     // of the stretch of glyphs being set
        u16 unitsPerEm = 1;
        f64 stretchStart = 0.0;             // pixels
        i64 stretchUnits = 0;               // from there, in the face's font units
        f64 end = 0.0;
        f64 inkEnd = 0.0;                   // without the spaces at the line's end
        bool full = false;                  // a space did not fit, so no glyph after it does
        char32_t beforeLeft = 0;
        char32_t left = 0;
        while (offset < text.size()) {
            usize length = 0;
            const char32_t character = layout_decode_utf8(text, offset, length);
            if (layout_is_line_end(character)) {
                break;
            }
            if (left != 0 && layout_may_break(beforeLeft, left, character)) {
                breaks = true;
                breakGlyphs = run.glyphs.size();
                breakOffset = offset;
                breakWidth = inkEnd;
            }
            const font_chain_glyph found = find_glyph(own, character, request.style.face);
            const bool joins =
              run.glyphs.size() > firstGlyph && found.family == previous.family && found.face == previous.face;
            if (joins) {
                stretchUnits += face->kerning(previous.glyph, found.glyph, found.face);
            } else {
                face = &family_at(own, found.family);
                unitsPerEm = face->units_per_em(found.face);
                stretchStart = end;
                stretchUnits = 0;
            }
            const i64 glyphEnd = stretchUnits + face->advance(found.glyph, found.face);
            const f64 glyphEndPx = stretchStart + layout_to_pixels(glyphEnd, sizePx, unitsPerEm);
            const bool space = layout_is_space(character);
            full = full || !layout_fits(request, glyphEndPx);
            if (full && !space) {
                if (wraps && breaks) {
                    run.glyphs.resize(breakGlyphs);
                    offset = breakOffset;
                    line.width = static_cast<f32>(breakWidth);
                    line.more = true;
                } else if (wraps && run.glyphs.size() > firstGlyph) {
                    line.width = static_cast<f32>(end);
                    line.brokeWord = true;
                    line.more = true;
                } else {
                    line.cut = true;
                }
                break;
            }
            if (!full) {
                run.glyphs.push_back({
                  .glyph = found.glyph,
                  .penX = static_cast<f32>(stretchStart + layout_to_pixels(stretchUnits, sizePx, unitsPerEm)),
                  .cluster = static_cast<u32>(offset),
                  .family = found.family,
                  .face = found.face,
                });
                stretchUnits = glyphEnd;
                end = glyphEndPx;
                inkEnd = space ? inkEnd : end;
                previous = found;
            }
            beforeLeft = left;
            left = character;
            offset += length;
        }
        line.contentEnd = offset;
        if (line.more) {
            return line;
        }

        // The line goes to a line end or the text's: past it, with whatever was cut before it.
        line.width = static_cast<f32>(end);
        offset = std::min(text.find_first_of("\r\n", offset), text.size());
        if (offset < text.size()) {
            offset += text.substr(offset).starts_with("\r\n") ? 2u : 1u;
            line.more = true;
        }
        return line;
    }

    void layout_cache::add_ellipsis(
      entry &run,
      const layout_request &request,
      f32 sizePx,
      usize firstGlyph,
      line_end &line
    ) const {
        // The run's own family draws it when it can, with three full stops if it has no U+2026; only then the chain.
        const font_family &own = request.style.family;
        font_chain_glyph dots = find_glyph(own, U'\u2026', request.style.face);
        u32 count = 1;
        if (dots.glyph == 0 || dots.family != 0) {
            const font_chain_glyph fullStop = find_glyph(own, U'.', request.style.face);
            if (fullStop.glyph != 0 && (dots.glyph == 0 || fullStop.family == 0)) {
                dots = fullStop;
                count = 3;
            }
        }
        if (dots.glyph == 0) {
            return;
        }
        const f64 advance = layout_advance_px(family_at(own, dots.family), dots.glyph, dots.face, sizePx);
        const f64 width = advance * static_cast<f64>(count);
        if (!layout_fits(request, width)) {
            return;
        }

        // It follows the last glyph with ink that leaves room for it.
        f64 end = 0.0;
        usize cluster = line.contentEnd;
        while (run.glyphs.size() > firstGlyph) {
            const positioned_glyph glyph = run.glyphs.back();
            usize length = 0;
            if (!layout_is_space(layout_decode_utf8(request.text, glyph.cluster, length))) {
                const f64 glyphEnd = static_cast<f64>(glyph.penX) +
                  layout_advance_px(family_at(own, glyph.family), glyph.glyph, glyph.face, sizePx);
                if (layout_fits(request, glyphEnd + width)) {
                    end = glyphEnd;
                    break;
                }
            }
            cluster = glyph.cluster;
            run.glyphs.pop_back();
        }
        for (u32 index = 0; index < count; ++index) {
            run.glyphs.push_back({
              .glyph = dots.glyph,
              .penX = static_cast<f32>(end + advance * static_cast<f64>(index)),
              .cluster = static_cast<u32>(cluster),
              .family = dots.family,
              .face = dots.face,
            });
        }
        line.width = static_cast<f32>(end + width);
    }

    font_chain_glyph layout_cache::find_glyph(
      const font_family &family,
      char32_t character,
      font_face_style style
    ) const noexcept {
        const font_chain_glyph found = family.find_in_chain(character, style);
        if (found.glyph != 0 || family.is_tofu() || mGlobalFallback.is_tofu()) {
            return found;
        }
        // A chain that lists the global fallback already looked there, and finds nothing in it now either.
        const u16 glyph = mGlobalFallback.glyph_for(character, style);
        if (glyph == 0) {
            return found;
        }
        return {
          .family = static_cast<u16>(family.chain_size()),
          .glyph = glyph,
          .face = mGlobalFallback.face_of(style),
        };
    }

    void layout_cache::report_missing(const font_family &family, char32_t character, std::string_view text) {
        ++mMissingCharacters;
        if constexpr (CONJURE_DEV_TOOLS_ENABLED) {
            const missing_character missing = {.family = family.identity(), .character = character};
            if (mReported.size() > LAYOUT_MAX_REPORTS || std::ranges::find(mReported, missing) != mReported.end()) {
                return;
            }
            mReported.push_back(missing);
            if (mReported.size() > LAYOUT_MAX_REPORTS) {
                CONJURE_LOG_WARN(LOG_TEXT, "TEXT_CHARACTER_MISSING: more characters have no font; they are not listed");
                return;
            }
            const u32 code = static_cast<u32>(character);
            const bool control = code < 0x20u || (code >= 0x7Fu && code < 0xA0u);
            CONJURE_LOG_WARN(
              LOG_TEXT,
              "TEXT_CHARACTER_MISSING: neither font {} nor its fallbacks have U+{:04X}{}{}{}, so it draws as the "
              "missing-character box; add a font that has it to the font document's 'fallback' list",
              family.data()->head.familyName,
              code,
              control ? "" : " (",
              control ? std::string_view() : text,
              control ? "" : ")"
            );
        } else {
            static_cast<void>(family);
            static_cast<void>(character);
            static_cast<void>(text);
        }
    }

    void layout_cache::unlink_recent(u32 index) noexcept {
        entry &cached = mEntries[index];
        if (cached.newer != LAYOUT_CACHE_NONE) {
            mEntries[cached.newer].older = cached.older;
        } else {
            mNewest = cached.older;
        }
        if (cached.older != LAYOUT_CACHE_NONE) {
            mEntries[cached.older].newer = cached.newer;
        } else {
            mOldest = cached.newer;
        }
        cached.newer = LAYOUT_CACHE_NONE;
        cached.older = LAYOUT_CACHE_NONE;
    }

    void layout_cache::link_newest(u32 index) noexcept {
        entry &cached = mEntries[index];
        cached.newer = LAYOUT_CACHE_NONE;
        cached.older = mNewest;
        if (mNewest != LAYOUT_CACHE_NONE) {
            mEntries[mNewest].newer = index;
        } else {
            mOldest = index;
        }
        mNewest = index;
    }
}
