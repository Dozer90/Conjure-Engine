#include "font_family_data.h"

#include "conjure/text/opentype_font.h"
#include "conjure/text/text_layout.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <format>
#include <utility>

// font_family (text_layout.h) and its cooked payload (font_family_data.h). The tofu family has no payload: every
// accessor answers for a code-built face of FONT_FAMILY_TOFU_UNITS_PER_EM whose every glyph is the missing glyph, one
// em wide.

namespace conjure::text {

    namespace {

        constexpr std::array<std::byte, 4> FONT_FAMILY_PAYLOAD_MAGIC = {
          std::byte{'C'},
          std::byte{'J'},
          std::byte{'F'},
          std::byte{'F'}
        };

        // The tofu family's face: an em of 1000 units, the box rising 800 above the baseline and 200 below it.
        constexpr u16 FONT_FAMILY_TOFU_UNITS_PER_EM = 1000;
        constexpr i16 FONT_FAMILY_TOFU_ASCENDER = 800;
        constexpr i16 FONT_FAMILY_TOFU_DESCENDER = -200;

        std::atomic<u64> fontFamilyIdentityCounter = 0;

        /*-------------------------------------------------------------------*/
        // Writing

        class font_payload_writer {
            private:
                std::vector<std::byte> *mOut = nullptr;

            public:
                explicit font_payload_writer(std::vector<std::byte> &out) noexcept :
                    mOut(&out) {}

            public:
                void u8_value(u8 value) {
                    mOut->push_back(static_cast<std::byte>(value));
                }

                void u16_value(u16 value) {
                    u8_value(static_cast<u8>(value & 0xFFu));
                    u8_value(static_cast<u8>(value >> 8));
                }

                void i16_value(i16 value) {
                    u16_value(static_cast<u16>(value));
                }

                void u32_value(u32 value) {
                    for (u32 shift = 0; shift < 32; shift += 8) {
                        u8_value(static_cast<u8>((value >> shift) & 0xFFu));
                    }
                }

                void u64_value(u64 value) {
                    u32_value(static_cast<u32>(value & 0xFFFFFFFFu));
                    u32_value(static_cast<u32>(value >> 32));
                }

                void bytes(std::span<const std::byte> data) {
                    mOut->insert(mOut->end(), data.begin(), data.end());
                }

                void text(std::string_view value) {
                    u32_value(static_cast<u32>(value.size()));
                    bytes(std::as_bytes(std::span<const char>(value.data(), value.size())));
                }
        };

        /*-------------------------------------------------------------------*/
        // Reading

        // Reads the payload front to back; the first read that would leave it sets the failure and every later read
        // gives 0.
        class font_payload_reader {
            private:
                std::span<const std::byte> mData = {};
                usize mOffset = 0;
                bool mFailed = false;

            public:
                explicit font_payload_reader(std::span<const std::byte> data) noexcept :
                    mData(data) {}

            public:
                [[nodiscard]] bool failed() const noexcept {
                    return mFailed;
                }

                [[nodiscard]] bool at_end() const noexcept {
                    return mOffset == mData.size();
                }

                [[nodiscard]] std::span<const std::byte> take(usize byteCount) noexcept {
                    if (mFailed || byteCount > mData.size() - mOffset) {
                        mFailed = true;
                        return {};
                    }
                    const std::span<const std::byte> taken = mData.subspan(mOffset, byteCount);
                    mOffset += byteCount;
                    return taken;
                }

                [[nodiscard]] u8 u8_value() noexcept {
                    const std::span<const std::byte> bytes = take(1);
                    return bytes.empty() ? u8{0} : static_cast<u8>(bytes[0]);
                }

                [[nodiscard]] u16 u16_value() noexcept {
                    const std::span<const std::byte> bytes = take(2);
                    if (bytes.empty()) {
                        return 0;
                    }
                    return static_cast<u16>(static_cast<u32>(bytes[0]) | (static_cast<u32>(bytes[1]) << 8));
                }

                [[nodiscard]] i16 i16_value() noexcept {
                    return static_cast<i16>(u16_value());
                }

                [[nodiscard]] u32 u32_value() noexcept {
                    const std::span<const std::byte> bytes = take(4);
                    if (bytes.empty()) {
                        return 0;
                    }
                    u32 value = 0;
                    for (usize index = 0; index < 4; ++index) {
                        value |= static_cast<u32>(bytes[index]) << (8 * index);
                    }
                    return value;
                }

                [[nodiscard]] u64 u64_value() noexcept {
                    const u64 low = u32_value();
                    return low | (static_cast<u64>(u32_value()) << 32);
                }

                // A count of records of 'recordBytes' each that must fit in what is left, so a damaged count cannot
                // make the caller reserve more than the payload holds.
                [[nodiscard]] u32 count(usize recordBytes) noexcept {
                    const u32 value = u32_value();
                    if (!mFailed && static_cast<usize>(value) > (mData.size() - mOffset) / recordBytes) {
                        mFailed = true;
                        return 0;
                    }
                    return value;
                }

                [[nodiscard]] std::string text() {
                    const u32 size = count(1);
                    const std::span<const std::byte> bytes = take(size);
                    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
                }
        };

        [[nodiscard]] core::error font_payload_error(std::string_view what) {
            return core::error(core::error_code::PARSE_FAILURE, std::format("cooked font payload: {}", what));
        }

        [[nodiscard]] core::result<detail::font_family_head> read_font_family_head(font_payload_reader &reader) {
            const std::span<const std::byte> magic = reader.take(FONT_FAMILY_PAYLOAD_MAGIC.size());
            if (reader.failed() || !std::equal(magic.begin(), magic.end(), FONT_FAMILY_PAYLOAD_MAGIC.begin())) {
                return font_payload_error("not a font payload");
            }
            const u32 version = reader.u32_value();
            if (version != detail::FONT_PAYLOAD_VERSION) {
                return font_payload_error(std::format("version {} is not {}", version, detail::FONT_PAYLOAD_VERSION));
            }
            const u8 mode = reader.u8_value();
            const u8 hinting = reader.u8_value();
            const u8 licenceType = reader.u8_value();
            const u8 noticeFileUnread = reader.u8_value();

            detail::font_family_head head = {};
            head.subpixelBelowPx = reader.u32_value();
            head.ascender = reader.i16_value();
            head.descender = reader.i16_value();
            head.lineGap = reader.i16_value();
            const u16 padding = reader.u16_value();
            head.familyName = reader.text();
            head.copyright = reader.text();
            head.notice = reader.text();
            head.licenceText = reader.text();
            head.noticeText = reader.text();
            head.missingFallback = reader.text();
            if (reader.failed()) {
                return font_payload_error("the head is truncated");
            }
            if (mode > static_cast<u8>(font_render_mode::SDF) || hinting > static_cast<u8>(font_hinting::NONE) ||
                licenceType >= static_cast<u8>(font_licence_type::COUNT) || noticeFileUnread > 1 || padding != 0) {
                return font_payload_error("a mode, hinting, licence type or flag outside its values");
            }
            const bool utf8 = core::str::is_valid_utf8(head.familyName) && core::str::is_valid_utf8(head.copyright) &&
              core::str::is_valid_utf8(head.notice) && core::str::is_valid_utf8(head.licenceText) &&
              core::str::is_valid_utf8(head.noticeText) && core::str::is_valid_utf8(head.missingFallback);
            if (!utf8) {
                return font_payload_error("a name, licence text or path is not UTF-8");
            }
            head.mode = static_cast<font_render_mode>(mode);
            head.hinting = static_cast<font_hinting>(hinting);
            head.licenceType = static_cast<font_licence_type>(licenceType);
            head.noticeFileUnread = noticeFileUnread != 0;
            return head;
        }

        void write_font_face(font_payload_writer &writer, font_face_style style, const detail::font_face_data &face) {
            writer.u8_value(static_cast<u8>(style));
            writer.u8_value(0);
            writer.u16_value(face.unitsPerEm);
            writer.u32_value(static_cast<u32>(face.characters.size()));
            for (const auto &[character, glyph] : face.characters) {
                writer.u32_value(static_cast<u32>(character));
                writer.u16_value(glyph);
            }
            writer.u32_value(static_cast<u32>(face.advances.size()));
            for (const u16 advance : face.advances) {
                writer.u16_value(advance);
            }
            writer.u32_value(static_cast<u32>(face.kerning.size()));
            for (const detail::font_kerning_pair &pair : face.kerning) {
                writer.u16_value(pair.left);
                writer.u16_value(pair.right);
                writer.i16_value(pair.value);
            }
            writer.u32_value(static_cast<u32>(face.program.size()));
            writer.bytes(face.program);
        }

        /// <summary>
        /// What is wrong with a face's tables; "" when every lookup into them is safe.
        /// </summary>
        [[nodiscard]] std::string_view font_face_problem(const detail::font_face_data &face, font_render_mode mode) {
            if (face.unitsPerEm < MIN_UNITS_PER_EM || face.unitsPerEm > MAX_UNITS_PER_EM) {
                return "a face's units per em are outside 16 to 16384";
            }
            if (face.advances.empty() || face.advances.size() > 0xFFFFu) {
                return "the advance table must hold 1 to 65535 glyphs";
            }
            const usize glyphCount = face.advances.size();
            for (usize index = 0; index < face.characters.size(); ++index) {
                const auto &[character, glyph] = face.characters[index];
                if (glyph == 0 || glyph >= glyphCount || character > MAX_FONT_CODE_POINT) {
                    return "a character maps to no glyph of the face";
                }
                if (index > 0 && face.characters[index - 1].first >= character) {
                    return "the characters are not in ascending order";
                }
            }
            for (usize index = 0; index < face.kerning.size(); ++index) {
                const detail::font_kerning_pair &pair = face.kerning[index];
                if (pair.left >= glyphCount || pair.right >= glyphCount || pair.value == 0) {
                    return "a kerning pair names a glyph past the face";
                }
                if (index > 0) {
                    const detail::font_kerning_pair &previous = face.kerning[index - 1];
                    if (std::pair(previous.left, previous.right) >= std::pair(pair.left, pair.right)) {
                        return "the kerning pairs are not in ascending order";
                    }
                }
            }
            if (mode == font_render_mode::DYNAMIC && face.program.empty()) {
                return "a DYNAMIC family carries no font program for a face";
            }
            if (mode != font_render_mode::DYNAMIC && !face.program.empty()) {
                return "a baked family carries a font program";
            }
            return {};
        }

        /// <summary>
        /// Reads one face's tables; the caller checks the reader and then font_face_problem().
        /// </summary>
        [[nodiscard]] detail::font_face_data read_font_face(font_payload_reader &reader) {
            detail::font_face_data face = {};
            face.unitsPerEm = reader.u16_value();
            const u32 characterCount = reader.count(6);
            face.characters.reserve(characterCount);
            for (u32 index = 0; index < characterCount; ++index) {
                const u32 character = reader.u32_value();
                const u16 glyph = reader.u16_value();
                face.characters.emplace_back(static_cast<char32_t>(character), glyph);
            }
            const u32 advanceCount = reader.count(2);
            face.advances.reserve(advanceCount);
            for (u32 index = 0; index < advanceCount; ++index) {
                face.advances.push_back(reader.u16_value());
            }
            const u32 pairCount = reader.count(6);
            face.kerning.reserve(pairCount);
            for (u32 index = 0; index < pairCount; ++index) {
                detail::font_kerning_pair pair = {};
                pair.left = reader.u16_value();
                pair.right = reader.u16_value();
                pair.value = reader.i16_value();
                face.kerning.push_back(pair);
            }
            const u32 programSize = reader.count(1);
            const std::span<const std::byte> program = reader.take(programSize);
            face.program.assign(program.begin(), program.end());
            return face;
        }

        /*-------------------------------------------------------------------*/
        // What a DYNAMIC family is prewarmed with

        void write_font_prewarm(font_payload_writer &writer, const detail::font_family_data &data) {
            writer.u32_value(static_cast<u32>(data.prewarmCharacters.size()));
            for (const char32_t character : data.prewarmCharacters) {
                writer.u32_value(static_cast<u32>(character));
            }
            writer.u32_value(static_cast<u32>(data.prewarmSizesPx.size()));
            for (const f32 sizePx : data.prewarmSizesPx) {
                writer.u32_value(std::bit_cast<u32>(sizePx));
            }
        }

        /// <summary>
        /// Reads the two lists into 'data', whose faces are read already; the caller checks the reader. False when a
        /// value is out of range or order, a character is not the regular face's, or there are more sizes than a glyph
        /// list may name: the pool walks the characters once for every size.
        /// </summary>
        [[nodiscard]] bool read_font_prewarm(font_payload_reader &reader, detail::font_family_data &data) {
            const std::vector<std::pair<char32_t, u16>> &regular =
              data.faces[static_cast<usize>(font_face_style::REGULAR)].characters;
            auto known = regular.begin();
            const u32 characterCount = reader.count(4);
            data.prewarmCharacters.reserve(characterCount);
            for (u32 index = 0; index < characterCount; ++index) {
                const char32_t character = static_cast<char32_t>(reader.u32_value());
                if (character > MAX_FONT_CODE_POINT || (index > 0 && data.prewarmCharacters.back() >= character)) {
                    return false;
                }
                while (known != regular.end() && known->first < character) {
                    ++known;
                }
                if (known == regular.end() || known->first != character) {
                    return false;
                }
                data.prewarmCharacters.push_back(character);
            }
            const u32 sizeCount = reader.count(4);
            if (sizeCount > MAX_FONT_SIZE_COUNT) {
                return false;
            }
            data.prewarmSizesPx.reserve(sizeCount);
            for (u32 index = 0; index < sizeCount; ++index) {
                const f32 sizePx = std::bit_cast<f32>(reader.u32_value());
                const f32 above = index == 0 ? 0.0f : data.prewarmSizesPx.back();
                // Written so that a NaN is refused too.
                if (!(sizePx > above && sizePx <= detail::MAX_TEXT_SIZE_PX)) {
                    return false;
                }
                data.prewarmSizesPx.push_back(sizePx);
            }
            return true;
        }

        /*-------------------------------------------------------------------*/
        // The atlas of a baked family

        constexpr usize FONT_FAMILY_ATLAS_IMAGE_BYTES = 20;

        void write_font_atlas(font_payload_writer &writer, const detail::font_atlas_data &atlas) {
            writer.u16_value(static_cast<u16>(atlas.pageSize));
            writer.u8_value(static_cast<u8>(atlas.spreadPx));
            writer.u8_value(atlas.antialias ? u8{1} : u8{0});
            writer.u16_value(static_cast<u16>(atlas.bucketsQuarterPx.size()));
            for (const u16 bucket : atlas.bucketsQuarterPx) {
                writer.u16_value(bucket);
            }
            writer.u32_value(static_cast<u32>(atlas.images.size()));
            for (const detail::font_atlas_image &image : atlas.images) {
                writer.u8_value(image.key.face);
                writer.u8_value(image.key.phase);
                writer.u16_value(image.key.bucket);
                writer.u16_value(image.key.glyph);
                writer.u16_value(image.placement.page);
                writer.u16_value(image.placement.x);
                writer.u16_value(image.placement.y);
                writer.u16_value(image.placement.width);
                writer.u16_value(image.placement.height);
                writer.i16_value(image.placement.bearingX);
                writer.i16_value(image.placement.bearingY);
            }
            writer.u16_value(static_cast<u16>(atlas.page_count()));
            writer.bytes(std::as_bytes(std::span<const u8>(atlas.pixels)));
        }

        /// <summary>
        /// Reads an atlas but its pages; the caller checks the reader, then font_atlas_problem(), then reads the pages.
        /// </summary>
        [[nodiscard]] detail::font_atlas_data read_font_atlas(font_payload_reader &reader, u32 &outPageCount) {
            detail::font_atlas_data atlas = {};
            atlas.pageSize = reader.u16_value();
            atlas.spreadPx = reader.u8_value();
            atlas.antialias = reader.u8_value() != 0;
            const u32 bucketCount = reader.u16_value();
            for (u32 index = 0; index < bucketCount && !reader.failed(); ++index) {
                atlas.bucketsQuarterPx.push_back(reader.u16_value());
            }
            const u32 imageCount = reader.count(FONT_FAMILY_ATLAS_IMAGE_BYTES);
            atlas.images.reserve(imageCount);
            for (u32 index = 0; index < imageCount; ++index) {
                detail::font_atlas_image image = {};
                image.key.face = reader.u8_value();
                image.key.phase = reader.u8_value();
                image.key.bucket = reader.u16_value();
                image.key.glyph = reader.u16_value();
                image.placement.page = reader.u16_value();
                image.placement.x = reader.u16_value();
                image.placement.y = reader.u16_value();
                image.placement.width = reader.u16_value();
                image.placement.height = reader.u16_value();
                image.placement.bearingX = reader.i16_value();
                image.placement.bearingY = reader.i16_value();
                atlas.images.push_back(image);
            }
            outPageCount = reader.u16_value();
            return atlas;
        }

        [[nodiscard]] bool font_atlas_place_valid(
          const glyph_placement &place,
          u32 pageSize,
          u32 pageCount
        ) noexcept {
            if (place.width == 0 || place.height == 0) {
                return place == glyph_placement{};
            }
            return place.page < pageCount && static_cast<u32>(place.x) + place.width <= pageSize &&
              static_cast<u32>(place.y) + place.height <= pageSize;
        }

        /// <summary>
        /// What is wrong with a baked family's atlas; "" when every lookup into it is safe.
        /// </summary>
        [[nodiscard]] std::string_view font_atlas_problem(const detail::font_family_data &data, u32 pageCount) {
            const detail::font_atlas_data &atlas = data.atlas;
            const bool sdf = data.head.mode == font_render_mode::SDF;
            if (atlas.pageSize < MIN_ATLAS_PAGE_SIZE || atlas.pageSize > MAX_ATLAS_PAGE_SIZE ||
                !std::has_single_bit(atlas.pageSize)) {
                return "the atlas page size is not a power of two from 256 to 4096";
            }
            const bool spreadValid = sdf ? atlas.spreadPx >= MIN_SDF_SPREAD_PX && atlas.spreadPx <= MAX_SDF_SPREAD_PX
                                         : atlas.spreadPx == 0;
            if (!spreadValid) {
                return "the distance spread is outside its values";
            }
            const std::vector<u16> &buckets = atlas.bucketsQuarterPx;
            if (buckets.empty() || (sdf && (buckets.size() != 1 || buckets.front() % 4 != 0))) {
                return "the bake sizes do not match the mode";
            }
            for (usize index = 0; index < buckets.size(); ++index) {
                if (buckets[index] == 0 || buckets[index] > detail::FONT_ATLAS_MAX_BUCKET_QUARTER_PX ||
                    (index > 0 && buckets[index - 1] >= buckets[index])) {
                    return "the bake sizes are not in ascending order";
                }
            }
            for (usize index = 0; index < atlas.images.size(); ++index) {
                const detail::font_atlas_image &image = atlas.images[index];
                if (image.key.face >= data.faces.size() || image.key.bucket >= buckets.size() ||
                    image.key.glyph >= data.faces[image.key.face].advances.size()) {
                    return "a glyph image names no glyph of the family";
                }
                const u32 phases = detail::font_atlas_phases(
                  data.head.mode,
                  atlas.antialias,
                  buckets[image.key.bucket],
                  data.head.subpixelBelowPx
                );
                if (image.key.phase >= phases) {
                    return "a glyph image names no phase of its size";
                }
                if (index > 0 && atlas.images[index - 1].key >= image.key) {
                    return "the glyph images are not in ascending order";
                }
                if (!font_atlas_place_valid(image.placement, atlas.pageSize, pageCount)) {
                    return "a glyph image lies outside its page";
                }
            }
            return {};
        }
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // The payload

    namespace detail {

        u64 next_font_family_identity() noexcept {
            return fontFamilyIdentityCounter.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        const glyph_placement *font_atlas_data::find(const font_atlas_key &key) const noexcept {
            const auto found = std::lower_bound(
              images.begin(),
              images.end(),
              key,
              [](const font_atlas_image &image, const font_atlas_key &value) { return image.key < value; }
            );
            return found != images.end() && found->key == key ? &found->placement : nullptr;
        }

        u32 font_atlas_phases(
          font_render_mode mode,
          bool antialias,
          u32 bucketQuarterPx,
          u32 subpixelBelowPx
        ) noexcept {
            const bool phased = mode == font_render_mode::RASTER && antialias && bucketQuarterPx < subpixelBelowPx * 4;
            return phased ? GLYPH_SUBPIXEL_PHASES : 1;
        }

        std::vector<std::byte> encode_font_family(const font_family_data &data) {
            std::vector<std::byte> out = {};
            font_payload_writer writer(out);
            writer.bytes(FONT_FAMILY_PAYLOAD_MAGIC);
            writer.u32_value(FONT_PAYLOAD_VERSION);
            writer.u8_value(static_cast<u8>(data.head.mode));
            writer.u8_value(static_cast<u8>(data.head.hinting));
            writer.u8_value(static_cast<u8>(data.head.licenceType));
            writer.u8_value(data.head.noticeFileUnread ? u8{1} : u8{0});
            writer.u32_value(data.head.subpixelBelowPx);
            writer.i16_value(data.head.ascender);
            writer.i16_value(data.head.descender);
            writer.i16_value(data.head.lineGap);
            writer.u16_value(0);
            writer.text(data.head.familyName);
            writer.text(data.head.copyright);
            writer.text(data.head.notice);
            writer.text(data.head.licenceText);
            writer.text(data.head.noticeText);
            writer.text(data.head.missingFallback);

            writer.u32_value(static_cast<u32>(data.fallbacks.size()));
            for (const assets::asset_id &document : data.fallbacks) {
                writer.u64_value(document.high());
                writer.u64_value(document.low());
            }

            const auto present = [](const font_face_data &face) { return face.present(); };
            writer.u32_value(static_cast<u32>(std::count_if(data.faces.begin(), data.faces.end(), present)));
            for (usize style = 0; style < data.faces.size(); ++style) {
                if (data.faces[style].present()) {
                    write_font_face(writer, static_cast<font_face_style>(style), data.faces[style]);
                }
            }
            if (data.head.mode == font_render_mode::DYNAMIC) {
                write_font_prewarm(writer, data);
            } else {
                write_font_atlas(writer, data.atlas);
            }
            return out;
        }

        core::result<font_family_head> decode_font_family_head(std::span<const std::byte> payload) {
            font_payload_reader reader(payload);
            return read_font_family_head(reader);
        }

        core::result<font_family_data> decode_font_family(std::span<const std::byte> payload) {
            font_payload_reader reader(payload);
            core::result<font_family_head> head = read_font_family_head(reader);
            if (!head.has_value()) {
                return std::move(head).get_error();
            }
            font_family_data data = {};
            data.head = std::move(head).value();

            const u32 fallbackCount = reader.count(16);
            data.fallbacks.reserve(fallbackCount);
            for (u32 index = 0; index < fallbackCount; ++index) {
                const u64 high = reader.u64_value();
                const u64 low = reader.u64_value();
                data.fallbacks.emplace_back(high, low);
            }
            if (reader.failed()) {
                return font_payload_error("the fallback list is truncated");
            }

            const u32 faceCount = reader.u32_value();
            if (reader.failed() || faceCount == 0 || faceCount > data.faces.size()) {
                return font_payload_error("a family has 1 to 4 faces");
            }
            usize nextStyle = 0;
            for (u32 index = 0; index < faceCount; ++index) {
                const usize style = reader.u8_value();
                const u8 reserved = reader.u8_value();
                font_face_data face = read_font_face(reader);
                if (reader.failed()) {
                    return font_payload_error("the tables are truncated");
                }
                const bool ordered = index == 0 ? style == 0 : style >= nextStyle && style < data.faces.size();
                if (!ordered || reserved != 0) {
                    return font_payload_error("the faces are not in ascending order from the regular one");
                }
                const std::string_view problem = font_face_problem(face, data.head.mode);
                if (!problem.empty()) {
                    return font_payload_error(problem);
                }
                data.faces[style] = std::move(face);
                nextStyle = style + 1;
            }
            if (data.head.mode == font_render_mode::DYNAMIC) {
                const bool valid = read_font_prewarm(reader, data);
                if (reader.failed()) {
                    return font_payload_error("the prewarm list is truncated");
                }
                if (!valid) {
                    return font_payload_error("the prewarm list is out of range or order, or not the regular face's");
                }
            } else {
                u32 pageCount = 0;
                data.atlas = read_font_atlas(reader, pageCount);
                if (reader.failed()) {
                    return font_payload_error("the atlas is truncated");
                }
                const std::string_view problem = font_atlas_problem(data, pageCount);
                if (!problem.empty()) {
                    return font_payload_error(problem);
                }
                const std::span<const std::byte> pages = reader.take(data.atlas.page_bytes() * pageCount);
                if (reader.failed()) {
                    return font_payload_error("the atlas pages are truncated");
                }
                const u8 *pixels = reinterpret_cast<const u8 *>(pages.data());
                data.atlas.pixels.assign(pixels, pixels + pages.size());
            }
            if (!reader.at_end()) {
                return font_payload_error("bytes follow the family's last part");
            }
            return data;
        }
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // font_family

    font_family::font_family(std::shared_ptr<const detail::font_family_data> data) noexcept :
        mData(std::move(data)) {}

    font_family font_family::create_fallback() {
        return font_family();
    }

    bool font_family::is_tofu() const noexcept {
        return mData == nullptr;
    }

    u64 font_family::identity() const noexcept {
        return mData == nullptr ? 0 : mData->identity;
    }

    font_render_mode font_family::mode() const noexcept {
        return mData == nullptr ? font_render_mode::DYNAMIC : mData->head.mode;
    }

    font_hinting font_family::hinting() const noexcept {
        return mData == nullptr ? font_hinting::LIGHT : mData->head.hinting;
    }

    u32 font_family::subpixel_below_px() const noexcept {
        return mData == nullptr ? DEFAULT_SUBPIXEL_BELOW_PX : mData->head.subpixelBelowPx;
    }

    assets::asset_id font_family::document() const noexcept {
        return mData == nullptr ? assets::asset_id() : mData->document;
    }

    bool font_family::has_face(font_face_style style) const noexcept {
        const usize index = static_cast<usize>(style);
        return mData != nullptr && index < mData->faces.size() && mData->faces[index].present();
    }

    font_face_style font_family::face_of(font_face_style style) const noexcept {
        return has_face(style) ? style : font_face_style::REGULAR;
    }

    line_metrics font_family::metrics_at(f32 sizePx) const noexcept {
        const f32 scale = sizePx / static_cast<f32>(units_per_em());
        const i32 ascender = mData == nullptr ? FONT_FAMILY_TOFU_ASCENDER : mData->head.ascender;
        const i32 descender = mData == nullptr ? FONT_FAMILY_TOFU_DESCENDER : mData->head.descender;
        const i32 lineGap = mData == nullptr ? 0 : mData->head.lineGap;
        line_metrics metrics = {};
        metrics.ascender = static_cast<f32>(ascender) * scale;
        metrics.descender = static_cast<f32>(descender) * scale;
        metrics.lineHeight = static_cast<f32>(ascender - descender + lineGap) * scale;
        return metrics;
    }

    u16 font_family::glyph_for(char32_t character, font_face_style style) const noexcept {
        if (mData == nullptr) {
            return 0;
        }
        const auto &characters = mData->face(style).characters;
        const auto found = std::lower_bound(
          characters.begin(),
          characters.end(),
          character,
          [](const std::pair<char32_t, u16> &entry, char32_t value) { return entry.first < value; }
        );
        if (found == characters.end() || found->first != character) {
            return 0;
        }
        return found->second;
    }

    u16 font_family::advance(u16 glyph, font_face_style style) const noexcept {
        if (mData == nullptr) {
            return FONT_FAMILY_TOFU_UNITS_PER_EM;
        }
        const std::vector<u16> &advances = mData->face(style).advances;
        return glyph < advances.size() ? advances[glyph] : u16{0};
    }

    i16 font_family::kerning(u16 left, u16 right, font_face_style style) const noexcept {
        if (mData == nullptr) {
            return 0;
        }
        const auto &pairs = mData->face(style).kerning;
        const auto key = std::pair(left, right);
        const auto found = std::lower_bound(
          pairs.begin(),
          pairs.end(),
          key,
          [](const detail::font_kerning_pair &pair, const std::pair<u16, u16> &value) {
              return std::pair(pair.left, pair.right) < value;
          }
        );
        if (found == pairs.end() || found->left != left || found->right != right) {
            return 0;
        }
        return found->value;
    }

    u16 font_family::units_per_em(font_face_style style) const noexcept {
        return mData == nullptr ? FONT_FAMILY_TOFU_UNITS_PER_EM : mData->face(style).unitsPerEm;
    }

    std::span<const std::byte> font_family::font_program(font_face_style style) const noexcept {
        if (mData == nullptr) {
            return {};
        }
        return mData->face(style).program;
    }

    std::span<const char32_t> font_family::prewarm_characters() const noexcept {
        return mData == nullptr ? std::span<const char32_t>() : std::span<const char32_t>(mData->prewarmCharacters);
    }

    std::span<const f32> font_family::prewarm_sizes() const noexcept {
        return mData == nullptr ? std::span<const f32>() : std::span<const f32>(mData->prewarmSizesPx);
    }

    usize font_family::chain_size() const noexcept {
        return mData == nullptr ? 1 : 1 + mData->chain.size();
    }

    const font_family &font_family::chain_family(usize index) const noexcept {
        CONJURE_ASSERT(index < chain_size(), "a font family's chain has fewer families");
        return index == 0 || index >= chain_size() ? *this : mData->chain[index - 1];
    }

    font_chain_glyph font_family::find_in_chain(char32_t character, font_face_style style) const noexcept {
        const usize count = chain_size();
        for (usize index = 0; index < count; ++index) {
            const font_family &family = chain_family(index);
            const u16 glyph = family.glyph_for(character, style);
            if (glyph != 0) {
                return {.family = static_cast<u16>(index), .glyph = glyph, .face = family.face_of(style)};
            }
        }
        return {.face = face_of(style)};
    }

    font_licence_record font_family::licence() const noexcept {
        if (mData == nullptr) {
            return {};
        }
        font_licence_record record = {};
        record.type = mData->head.licenceType;
        record.copyright = mData->head.copyright;
        record.notice = mData->head.notice;
        record.licenceText = mData->head.licenceText;
        record.noticeText = mData->head.noticeText;
        return record;
    }

    const std::shared_ptr<const detail::font_family_data> &font_family::data() const noexcept {
        return mData;
    }
}
