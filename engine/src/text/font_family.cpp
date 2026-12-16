#include "font_family_data.h"

#include "conjure/text/opentype_font.h"
#include "conjure/text/text_layout.h"

#include "conjure/core/error.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <atomic>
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
            const u8 reserved = reader.u8_value();

            detail::font_family_head head = {};
            head.subpixelBelowPx = reader.u32_value();
            head.unitsPerEm = reader.u16_value();
            head.ascender = reader.i16_value();
            head.descender = reader.i16_value();
            head.lineGap = reader.i16_value();
            head.familyName = reader.text();
            head.copyright = reader.text();
            head.notice = reader.text();
            head.licenceText = reader.text();
            if (reader.failed()) {
                return font_payload_error("the head is truncated");
            }
            if (mode > static_cast<u8>(font_render_mode::SDF) || hinting > static_cast<u8>(font_hinting::NONE) ||
                licenceType >= static_cast<u8>(font_licence_type::COUNT) || reserved != 0) {
                return font_payload_error("a mode, hinting or licence type outside its names");
            }
            if (head.unitsPerEm < MIN_UNITS_PER_EM || head.unitsPerEm > MAX_UNITS_PER_EM) {
                return font_payload_error(std::format("units per em {} is outside 16 to 16384", head.unitsPerEm));
            }
            const bool utf8 = core::str::is_valid_utf8(head.familyName) && core::str::is_valid_utf8(head.copyright) &&
              core::str::is_valid_utf8(head.notice) && core::str::is_valid_utf8(head.licenceText);
            if (!utf8) {
                return font_payload_error("a name or licence text is not UTF-8");
            }
            head.mode = static_cast<font_render_mode>(mode);
            head.hinting = static_cast<font_hinting>(hinting);
            head.licenceType = static_cast<font_licence_type>(licenceType);
            return head;
        }
    }

    /*=======================================================================*/
    /*=======================================================================*/
    // The payload

    namespace detail {

        u64 next_font_family_identity() noexcept {
            return fontFamilyIdentityCounter.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        std::vector<std::byte> encode_font_family(const font_family_data &data) {
            std::vector<std::byte> out = {};
            font_payload_writer writer(out);
            writer.bytes(FONT_FAMILY_PAYLOAD_MAGIC);
            writer.u32_value(FONT_PAYLOAD_VERSION);
            writer.u8_value(static_cast<u8>(data.head.mode));
            writer.u8_value(static_cast<u8>(data.head.hinting));
            writer.u8_value(static_cast<u8>(data.head.licenceType));
            writer.u8_value(0);
            writer.u32_value(data.head.subpixelBelowPx);
            writer.u16_value(data.head.unitsPerEm);
            writer.i16_value(data.head.ascender);
            writer.i16_value(data.head.descender);
            writer.i16_value(data.head.lineGap);
            writer.text(data.head.familyName);
            writer.text(data.head.copyright);
            writer.text(data.head.notice);
            writer.text(data.head.licenceText);

            writer.u32_value(static_cast<u32>(data.characters.size()));
            for (const auto &[character, glyph] : data.characters) {
                writer.u32_value(static_cast<u32>(character));
                writer.u16_value(glyph);
            }
            writer.u32_value(static_cast<u32>(data.advances.size()));
            for (const u16 advance : data.advances) {
                writer.u16_value(advance);
            }
            writer.u32_value(static_cast<u32>(data.kerning.size()));
            for (const font_kerning_pair &pair : data.kerning) {
                writer.u16_value(pair.left);
                writer.u16_value(pair.right);
                writer.i16_value(pair.value);
            }
            writer.u32_value(static_cast<u32>(data.program.size()));
            writer.bytes(data.program);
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

            const u32 characterCount = reader.count(6);
            data.characters.reserve(characterCount);
            for (u32 index = 0; index < characterCount; ++index) {
                const u32 character = reader.u32_value();
                const u16 glyph = reader.u16_value();
                data.characters.emplace_back(static_cast<char32_t>(character), glyph);
            }
            const u32 advanceCount = reader.count(2);
            data.advances.reserve(advanceCount);
            for (u32 index = 0; index < advanceCount; ++index) {
                data.advances.push_back(reader.u16_value());
            }
            const u32 pairCount = reader.count(6);
            data.kerning.reserve(pairCount);
            for (u32 index = 0; index < pairCount; ++index) {
                font_kerning_pair pair = {};
                pair.left = reader.u16_value();
                pair.right = reader.u16_value();
                pair.value = reader.i16_value();
                data.kerning.push_back(pair);
            }
            const u32 programSize = reader.count(1);
            const std::span<const std::byte> program = reader.take(programSize);
            data.program.assign(program.begin(), program.end());
            if (reader.failed()) {
                return font_payload_error("the tables are truncated");
            }
            if (!reader.at_end()) {
                return font_payload_error("bytes follow the font program");
            }

            if (data.advances.empty() || data.advances.size() > 0xFFFFu) {
                return font_payload_error("the advance table must hold 1 to 65535 glyphs");
            }
            const usize glyphCount = data.advances.size();
            for (usize index = 0; index < data.characters.size(); ++index) {
                const auto &[character, glyph] = data.characters[index];
                if (glyph == 0 || glyph >= glyphCount || character > 0x10FFFFu) {
                    return font_payload_error("a character maps to no glyph of the face");
                }
                if (index > 0 && data.characters[index - 1].first >= character) {
                    return font_payload_error("the characters are not in ascending order");
                }
            }
            for (usize index = 0; index < data.kerning.size(); ++index) {
                const font_kerning_pair &pair = data.kerning[index];
                if (pair.left >= glyphCount || pair.right >= glyphCount || pair.value == 0) {
                    return font_payload_error("a kerning pair names a glyph past the face");
                }
                if (index > 0) {
                    const font_kerning_pair &previous = data.kerning[index - 1];
                    if (std::pair(previous.left, previous.right) >= std::pair(pair.left, pair.right)) {
                        return font_payload_error("the kerning pairs are not in ascending order");
                    }
                }
            }
            if (data.head.mode == font_render_mode::DYNAMIC && data.program.empty()) {
                return font_payload_error("a DYNAMIC family carries no font program");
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

    u16 font_family::glyph_for(char32_t character) const noexcept {
        if (mData == nullptr) {
            return 0;
        }
        const auto &characters = mData->characters;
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

    u16 font_family::advance(u16 glyph) const noexcept {
        if (mData == nullptr) {
            return FONT_FAMILY_TOFU_UNITS_PER_EM;
        }
        return glyph < mData->advances.size() ? mData->advances[glyph] : u16{0};
    }

    i16 font_family::kerning(u16 left, u16 right) const noexcept {
        if (mData == nullptr) {
            return 0;
        }
        const auto &pairs = mData->kerning;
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

    u16 font_family::units_per_em() const noexcept {
        return mData == nullptr ? FONT_FAMILY_TOFU_UNITS_PER_EM : mData->head.unitsPerEm;
    }

    std::span<const std::byte> font_family::font_program() const noexcept {
        if (mData == nullptr) {
            return {};
        }
        return mData->program;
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
        return record;
    }

    const std::shared_ptr<const detail::font_family_data> &font_family::data() const noexcept {
        return mData;
    }
}
