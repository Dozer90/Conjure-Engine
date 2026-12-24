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

// The layout cache (text_layout.h): one line, one style, one code point per glyph, kerning between neighbours of one
// face. Pen positions are summed in font units (integers) and scaled once per glyph, exactly (layout_to_pixels), so a
// long run collects no rounding and one that fills its box to the pixel fits it; a stretch of glyphs of another face
// has its own em, so it starts counting again from where the last ended.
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

        [[nodiscard]] u64 layout_cache_key(const layout_request &request) noexcept {
            u64 hash = core::hash::fnv1a64(request.text);
            hash = core::hash::combine(hash, request.style.family.identity());
            hash = core::hash::combine(hash, std::bit_cast<u32>(request.style.sizePx));
            hash = core::hash::combine(hash, static_cast<u64>(request.style.face));
            return core::hash::combine(hash, std::bit_cast<u32>(request.maxWidthPx));
        }

        // Font units in pixels. Multiplied before it is divided, in f64: at 16 px, three ems of a font of 1,000 units
        // an em end at 48 px, not a rounding of 16 / 1000 past it.
        [[nodiscard]] f64 layout_to_pixels(i64 units, f32 sizePx, u16 unitsPerEm) noexcept {
            return static_cast<f64>(units) * static_cast<f64>(sizePx) / static_cast<f64>(unitsPerEm);
        }

        [[nodiscard]] bool layout_fits(f64 endPx, f32 widthPx) noexcept {
            return endPx <= static_cast<f64>(widthPx) + LAYOUT_WIDTH_SLACK_PX;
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
        if (!std::isfinite(request.maxWidthPx) || request.maxWidthPx < 0.0f) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("maximum width {} px is not a finite width of 0 or more", request.maxWidthPx)
            );
        }
        if (request.text.size() > std::numeric_limits<u32>::max() || !core::str::is_valid_utf8(request.text)) {
            return core::error(core::error_code::INVALID_ARGUMENT, "text to lay out is not UTF-8");
        }

        const u64 key = layout_cache_key(request);
        const u64 family = request.style.family.identity();
        const u32 sizeBits = std::bit_cast<u32>(sizePx);
        const u32 maxWidthBits = std::bit_cast<u32>(request.maxWidthPx);
        const usize bucket = static_cast<usize>(key) & (mBuckets.size() - 1);
        for (u32 index = mBuckets[bucket]; index != LAYOUT_CACHE_NONE; index = mEntries[index].bucketNext) {
            entry &cached = mEntries[index];
            const bool same = cached.key == key && cached.family == family && cached.sizeBits == sizeBits &&
              cached.face == request.style.face && cached.maxWidthBits == maxWidthBits && cached.text == request.text;
            if (same) {
                unlink_recent(index);
                link_newest(index);
                return laid_out_text{cached.glyphs, cached.metrics};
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
        cached.maxWidthBits = maxWidthBits;
        cached.face = request.style.face;
        cached.text.assign(request.text);
        cached.bucketNext = mBuckets[bucket];
        mBuckets[bucket] = index;
        link_newest(index);

        const font_family &own = request.style.family;
        const line_metrics lineMetrics = own.metrics_at(sizePx);
        cached.glyphs.clear();
        cached.metrics = {};
        font_chain_glyph previous = {};
        const font_family *face = &own;     // of the stretch of glyphs being set
        u16 unitsPerEm = 1;
        f64 stretchStart = 0.0;             // pixels
        i64 stretchUnits = 0;               // from there, in the face's font units
        f64 end = 0.0;
        bool truncated = false;
        usize offset = 0;
        while (offset < request.text.size()) {
            usize length = 0;
            const char32_t character = layout_decode_utf8(request.text, offset, length);
            const font_chain_glyph found = find_glyph(own, character, request.style.face);
            const bool joins =
              !cached.glyphs.empty() && found.family == previous.family && found.face == previous.face;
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
            if (request.maxWidthPx > 0.0f && !layout_fits(glyphEndPx, request.maxWidthPx)) {
                truncated = true;
                break;
            }
            if (found.glyph == 0 && !own.is_tofu()) {
                report_missing(own, character, request.text.substr(offset, length));
            }
            cached.glyphs.push_back({
              .glyph = found.glyph,
              .penX = static_cast<f32>(stretchStart + layout_to_pixels(stretchUnits, sizePx, unitsPerEm)),
              .cluster = static_cast<u32>(offset),
              .family = found.family,
              .face = found.face,
            });
            stretchUnits = glyphEnd;
            end = glyphEndPx;
            previous = found;
            offset += length;
        }
        cached.metrics.size = math::vec2(static_cast<f32>(end), lineMetrics.lineHeight);
        cached.metrics.baseline = lineMetrics.ascender;
        cached.metrics.lineCount = 1;
        cached.metrics.truncated = truncated;
        return laid_out_text{cached.glyphs, cached.metrics};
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
