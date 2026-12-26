#include "renderer/import/image_loader.h"
#include "renderer/import/jpeg_xl_codec.h"

#include "conjure/renderer/jpeg_xl.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"

#include <stb_image.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    /// <summary>
    /// Releases stb's pixel allocation when the decoded data has been copied out.
    /// </summary>
    struct stb_deleter {
        void operator()(void *pixels) const noexcept {
            stbi_image_free(pixels);
        }
    };

    [[nodiscard]] core::error image_loader_decode_failure() {
        const char *detail = stbi_failure_reason();
        const std::string_view reason = detail != nullptr ? std::string_view(detail) : std::string_view("unknown error");
        const std::string_view meaning = reason == "unknown image type" ?
          "This file isn't a picture in a format Conjure can read." :
          "This picture can't be read. The file is damaged or incomplete.";
        return core::make_error(renderer_error::DECODE_FAILED, "{} (stb_image: {})", meaning, reason);
    }

    [[nodiscard]] bool too_large(std::span<const std::byte> encoded) noexcept {
        return encoded.size() > static_cast<usize>(std::numeric_limits<int>::max());
    }

    [[nodiscard]] bool exceeds_texel_limit(int width, int height) noexcept {
        const bool tooWide = static_cast<u32>(width) > texture_asset::MAX_DIMENSION;
        const bool tooTall = static_cast<u32>(height) > texture_asset::MAX_DIMENSION;
        return tooWide || tooTall;
    }

    /// <summary>
    /// Fails with INVALID_ARGUMENT when the header alone already names a size above the texel limit,
    /// so an oversized image is refused before stb allocates and decodes it. A header stb cannot read
    /// passes: the decode that follows reports it.
    /// </summary>
    [[nodiscard]] core::result<void> check_header_size(std::span<const std::byte> encoded, std::string_view caller) {
        int width = 0;
        int height = 0;
        int channels = 0;
        const int known = stbi_info_from_memory(
          reinterpret_cast<const stbi_uc *>(encoded.data()),
          static_cast<int>(encoded.size()),
          &width,
          &height,
          &channels
        );
        if (known == 0 || !exceeds_texel_limit(width, height)) {
            return core::result<void>();
        }
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "{}: {}x{} exceeds the {} texel limit",
          caller,
          width,
          height,
          texture_asset::MAX_DIMENSION
        );
    }

    /*-----------------------------------------------------------------------*/
    // Radiance .hdr
    //
    // The engine reads Radiance files itself rather than through stb_image: GCC 15 at -O2 and above miscompiles
    // stb_image's flat-scanline loop (its jump threading leaves the loop after the first row), so an uncompressed
    // file decoded to its first row followed by uninitialised memory, and two bakes of the same file differed
    // (code sweep W5-ENV-BAKE-NONDETERMINISM). The reader takes the header and scanline formats stb_image takes and
    // converts the same way, so a file stb_image read correctly decodes to the same floats, with one exception: at a
    // width of 8 to 32767, once a file's first scanline is flat stb_image reads every later scanline as flat, while
    // this reader, like Radiance's own, decides each scanline, so a later flat scanline that starts with the
    // non-normalised pixel 2, 2, <128 is taken as a run-length marker here. Deciding per scanline is also what reads
    // a file mixing both kinds, which stb_image mangles. Unlike stb_image the reader refuses data that ends before
    // the last scanline instead of filling the rest with unread bytes.

    constexpr std::string_view RADIANCE_SIGNATURE = "#?RADIANCE\n";
    constexpr std::string_view RGBE_SIGNATURE = "#?RGBE\n";
    constexpr std::string_view RADIANCE_FORMAT = "FORMAT=32-bit_rle_rgbe";
    constexpr std::string_view RADIANCE_HEIGHT_PREFIX = "-Y ";
    constexpr std::string_view RADIANCE_WIDTH_PREFIX = "+X ";
    // The white space strtol skips before a number (isspace in the C locale), '\n' aside since it ends the line.
    constexpr std::string_view RADIANCE_LINE_SPACE = " \t\v\f\r";
    constexpr usize RGBE_BYTES = 4;
    // New-style run-length scanlines (2, 2, width high byte, width low byte) exist for widths in [8, 32767] only.
    constexpr u32 RLE_MIN_WIDTH = 8;
    constexpr u32 RLE_MAX_WIDTH = 0x7FFF;
    constexpr u8 RLE_MARKER = 2;
    constexpr u8 RLE_RUN_FLAG = 128;
    constexpr usize RLE_LONGEST_RUN = 127;
    // A mantissa byte times 2^(exponent - 136) is the radiance: the exponent is biased by 128 and the mantissa holds
    // 8 fraction bits.
    constexpr int RGBE_EXPONENT_BIAS = 128 + 8;
    // stb_image reduces HDR to 8 bits with this gamma (the default of stbi_hdr_to_ldr_gamma) and a scale of 1.
    constexpr f32 HDR_TO_LDR_GAMMA = 1.0f / 2.2f;

    struct radiance_size {
        u32 width = 0;
        u32 height = 0;
    };

    /// <summary>
    /// The read position in a Radiance file.
    /// </summary>
    struct radiance_cursor {
        std::span<const std::byte> bytes = {};
        usize offset = 0;

        [[nodiscard]] usize remaining() const noexcept {
            return bytes.size() - offset;
        }

        [[nodiscard]] u8 peek(usize ahead) const noexcept {
            return static_cast<u8>(bytes[offset + ahead]);
        }
    };

    [[nodiscard]] std::string_view as_text(std::span<const std::byte> bytes) noexcept {
        return std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    /// <summary>
    /// True for data that opens with a Radiance signature line, the test stb_image applies.
    /// </summary>
    [[nodiscard]] bool is_radiance(std::span<const std::byte> encoded) noexcept {
        const std::string_view text = as_text(encoded);
        return text.starts_with(RADIANCE_SIGNATURE) || text.starts_with(RGBE_SIGNATURE);
    }

    [[nodiscard]] core::error radiance_failure(std::string_view caller, std::string_view reason) {
        return core::make_error(renderer_error::DECODE_FAILED, "{}: Radiance .hdr: {}", caller, reason);
    }

    /// <summary>
    /// The next header line without its '\n', or the rest of the data when no '\n' is left (empty at the end).
    /// </summary>
    [[nodiscard]] std::string_view read_line(radiance_cursor &cursor) noexcept {
        const std::string_view rest = as_text(cursor.bytes.subspan(cursor.offset));
        const usize end = rest.find('\n');
        if (end == std::string_view::npos) {
            cursor.offset = cursor.bytes.size();
            return rest;
        }
        cursor.offset += end + 1;
        return rest.substr(0, end);
    }

    /// <summary>
    /// Reads "prefix number" off the front of 'text' and leaves 'text' after the number. The number is read as
    /// stb_image's strtol reads it: white space (a line holds no '\n') and one '+' allowed before the digits. A
    /// number too large for a u32 reads as the largest u32, so the caller's size limit refuses it. False when the
    /// prefix or the digits are missing.
    /// </summary>
    [[nodiscard]] bool read_dimension(std::string_view &text, std::string_view prefix, u32 &value) noexcept {
        if (!text.starts_with(prefix)) {
            return false;
        }
        text.remove_prefix(prefix.size());
        text.remove_prefix(std::min(text.find_first_not_of(RADIANCE_LINE_SPACE), text.size()));
        if (text.starts_with('+')) {
            text.remove_prefix(1);
        }
        const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec == std::errc::result_out_of_range) {
            value = std::numeric_limits<u32>::max();
        } else if (parsed.ec != std::errc{}) {
            return false;
        }
        text.remove_prefix(static_cast<usize>(parsed.ptr - text.data()));
        return true;
    }

    /// <summary>
    /// The resolution line "-Y height +X width": rows top to bottom, pixels left to right, the only orientation
    /// stb_image reads. Anything after the width is ignored, as stb_image ignores it.
    /// </summary>
    [[nodiscard]] core::result<radiance_size> parse_resolution(std::string_view line, std::string_view caller) {
        radiance_size size = {};
        std::string_view rest = line;
        const bool heightRead = read_dimension(rest, RADIANCE_HEIGHT_PREFIX, size.height);
        if (heightRead) {
            rest.remove_prefix(std::min(rest.find_first_not_of(' '), rest.size()));
        }
        if (!heightRead || !read_dimension(rest, RADIANCE_WIDTH_PREFIX, size.width)) {
            return radiance_failure(caller, "the resolution line is not \"-Y <height> +X <width>\"");
        }
        if (size.width == 0 || size.height == 0) {
            return radiance_failure(caller, "the image is empty");
        }
        return size;
    }

    /// <summary>
    /// The fewest bytes a scanline of 'width' pixels can take: flat RGBE, or, at a width that allows run-length
    /// scanlines, the 4-byte marker and per channel one 2-byte run for every 127 pixels (the longest run).
    /// </summary>
    [[nodiscard]] usize smallest_scanline(u32 width) noexcept {
        const usize flat = static_cast<usize>(width) * RGBE_BYTES;
        if (width < RLE_MIN_WIDTH || width > RLE_MAX_WIDTH) {
            return flat;
        }
        const usize runsPerChannel = (static_cast<usize>(width) + RLE_LONGEST_RUN - 1) / RLE_LONGEST_RUN;
        return std::min(flat, RGBE_BYTES + RGBE_BYTES * 2 * runsPerChannel);
    }

    /// <summary>
    /// True when the next scanline is new-style run-length data, by the test stb_image and Radiance's own reader
    /// apply: the marker 2, 2 and a width high byte below 128. A normalised flat pixel cannot start that way, since
    /// its largest mantissa is at least 128.
    /// </summary>
    [[nodiscard]] bool starts_run_length_scanline(const radiance_cursor &cursor, u32 width) noexcept {
        if (width < RLE_MIN_WIDTH || width > RLE_MAX_WIDTH || cursor.remaining() < RGBE_BYTES) {
            return false;
        }
        return cursor.peek(0) == RLE_MARKER && cursor.peek(1) == RLE_MARKER && (cursor.peek(2) & RLE_RUN_FLAG) == 0;
    }

    [[nodiscard]] core::result<void> read_flat_scanline(
      radiance_cursor &cursor,
      std::span<u8> scanline,
      std::string_view caller
    ) {
        if (cursor.remaining() < scanline.size()) {
            return radiance_failure(caller, "the file is truncated");
        }
        std::memcpy(scanline.data(), cursor.bytes.data() + cursor.offset, scanline.size());
        cursor.offset += scanline.size();
        return core::result<void>();
    }

    /// <summary>
    /// Reads one new-style run-length scanline into 'scanline' (RGBE per pixel): the marker with the width, then
    /// each channel in turn as runs (a count above 128, then one byte repeated count - 128 times) and literal chunks
    /// (a count of 1 to 128, then as many bytes). A width other than the image's, and a chunk that is empty or
    /// longer than the pixels left, fail as they do in stb_image.
    /// </summary>
    [[nodiscard]] core::result<void> read_run_length_scanline(
      radiance_cursor &cursor,
      std::span<u8> scanline,
      u32 width,
      std::string_view caller
    ) {
        const u32 encodedWidth = (static_cast<u32>(cursor.peek(2)) << 8u) | static_cast<u32>(cursor.peek(3));
        if (encodedWidth != width) {
            return radiance_failure(caller, "a run-length scanline does not match the image width");
        }
        cursor.offset += RGBE_BYTES;
        for (usize channel = 0; channel < RGBE_BYTES; ++channel) {
            usize pixel = 0;
            while (pixel < width) {
                if (cursor.remaining() == 0) {
                    return radiance_failure(caller, "the file is truncated");
                }
                const u8 count = cursor.peek(0);
                cursor.offset += 1;
                const bool run = count > RLE_RUN_FLAG;
                const usize length = run ? static_cast<usize>(count - RLE_RUN_FLAG) : static_cast<usize>(count);
                if (length == 0 || length > width - pixel) {
                    return radiance_failure(caller, "a run-length chunk is empty or longer than its scanline");
                }
                const usize payload = run ? 1 : length;
                if (cursor.remaining() < payload) {
                    return radiance_failure(caller, "the file is truncated");
                }
                for (usize index = 0; index < length; ++index) {
                    scanline[(pixel + index) * RGBE_BYTES + channel] = cursor.peek(run ? 0 : index);
                }
                cursor.offset += payload;
                pixel += length;
            }
        }
        return core::result<void>();
    }

    /// <summary>
    /// One scanline of RGBE to RGB floats: mantissa x 2^(exponent - 136), black for exponent 0. Every product is
    /// exact in a float (the darkest are denormals), so the floats are the same on every platform and the same as
    /// stb_image's.
    /// </summary>
    void convert_scanline(std::span<const u8> scanline, std::span<f32> row) noexcept {
        const usize width = row.size() / 3;
        for (usize pixel = 0; pixel < width; ++pixel) {
            const int exponent = scanline[pixel * RGBE_BYTES + 3];
            const f32 scale = exponent == 0 ? 0.0f : std::ldexp(1.0f, exponent - RGBE_EXPONENT_BIAS);
            for (usize channel = 0; channel < 3; ++channel) {
                row[pixel * 3 + channel] = static_cast<f32>(scanline[pixel * RGBE_BYTES + channel]) * scale;
            }
        }
    }

    /// <summary>
    /// Decodes a Radiance file (is_radiance) to RGB floats, rows top to bottom. The header lines up to the first
    /// empty one must include FORMAT=32-bit_rle_rgbe; the others (comments, EXPOSURE, ...) are skipped, as stb_image
    /// skips them, and so is anything after the last scanline. Each scanline is new-style run-length data or flat
    /// RGBE, decided scanline by scanline. Fails with INVALID_ARGUMENT for a size above texture_asset::MAX_DIMENSION
    /// and DECODE_FAILED for a malformed header or scanline or data too short for the size, both checked before the
    /// pixels are allocated where the header alone shows them.
    /// </summary>
    [[nodiscard]] core::result<detail::decoded_hdr_image> decode_radiance(
      std::span<const std::byte> encoded,
      std::string_view caller
    ) {
        radiance_cursor cursor = {};
        cursor.bytes = encoded;
        static_cast<void>(read_line(cursor));       // the signature line, checked by is_radiance
        bool formatFound = false;
        for (std::string_view line = read_line(cursor); !line.empty(); line = read_line(cursor)) {
            formatFound = formatFound || line == RADIANCE_FORMAT;
        }
        if (!formatFound) {
            return radiance_failure(caller, "the header names no FORMAT=32-bit_rle_rgbe");
        }
        radiance_size size = {};
        CONJURE_TRY_ASSIGN(size, parse_resolution(read_line(cursor), caller));
        if (size.width > texture_asset::MAX_DIMENSION || size.height > texture_asset::MAX_DIMENSION) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "{}: {}x{} exceeds the {} texel limit",
              caller,
              size.width,
              size.height,
              texture_asset::MAX_DIMENSION
            );
        }
        if (cursor.remaining() / size.height < smallest_scanline(size.width)) {
            return radiance_failure(caller, "the file is truncated");
        }

        detail::decoded_hdr_image image = {};
        image.width = size.width;
        image.height = size.height;
        const usize rowLength = static_cast<usize>(size.width) * 3;
        image.rgb.resize(rowLength * size.height);
        std::vector<u8> scanline(static_cast<usize>(size.width) * RGBE_BYTES, 0);
        for (u32 y = 0; y < size.height; ++y) {
            if (starts_run_length_scanline(cursor, size.width)) {
                CONJURE_TRY(read_run_length_scanline(cursor, scanline, size.width, caller));
            } else {
                CONJURE_TRY(read_flat_scanline(cursor, scanline, caller));
            }
            convert_scanline(scanline, std::span<f32>(image.rgb).subspan(y * rowLength, rowLength));
        }
        return image;
    }

    /// <summary>
    /// RGBA8 from a decoded Radiance image, the way stb_image reduces HDR to 8 bits: each channel raised to 1/2.2,
    /// times 255, rounded half up and clamped to 255; alpha opaque.
    /// </summary>
    [[nodiscard]] detail::decoded_image reduce_radiance(const detail::decoded_hdr_image &hdr) {
        detail::decoded_image image = {};
        image.width = hdr.width;
        image.height = hdr.height;
        const usize pixelCount = static_cast<usize>(hdr.width) * hdr.height;
        image.rgba.resize(pixelCount * 4);
        for (usize pixel = 0; pixel < pixelCount; ++pixel) {
            for (usize channel = 0; channel < 3; ++channel) {
                const f64 linear = static_cast<f64>(hdr.rgb[pixel * 3 + channel]);
                const f32 encoded = static_cast<f32>(std::pow(linear, static_cast<f64>(HDR_TO_LDR_GAMMA)));
                const f32 scaled = std::clamp(encoded * 255.0f + 0.5f, 0.0f, 255.0f);
                image.rgba[pixel * 4 + channel] = static_cast<std::byte>(static_cast<u8>(scaled));
            }
            image.rgba[pixel * 4 + 3] = std::byte{0xFF};
        }
        return image;
    }
}

core::result<detail::decoded_image> conjure::renderer::detail::decode_rgba8(
  std::span<const std::byte> encoded,
  texture_colour_space colourSpace,
  core::jobs::job_system *jobs
) {
    if (is_jpeg_xl(encoded)) {
        return decode_jpeg_xl_rgba8(encoded, colourSpace, jobs);
    }
    if (encoded.empty()) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "decode_rgba8: no data");
    }
    if (too_large(encoded)) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "decode_rgba8: file larger than 2 GiB");
    }
    if (is_radiance(encoded)) {
        detail::decoded_hdr_image hdr = {};
        CONJURE_TRY_ASSIGN(hdr, decode_radiance(encoded, "decode_rgba8"));
        return reduce_radiance(hdr);
    }
    CONJURE_TRY(check_header_size(encoded, "decode_rgba8"));

    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<stbi_uc, stb_deleter> pixels(stbi_load_from_memory(
      reinterpret_cast<const stbi_uc *>(encoded.data()),
      static_cast<int>(encoded.size()),
      &width,
      &height,
      &channels,
      4
    ));
    if (pixels == nullptr || width <= 0 || height <= 0) {
        return image_loader_decode_failure();
    }
    // The header check above covers every format stb can describe; this one stays as the backstop.
    if (exceeds_texel_limit(width, height)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "decode_rgba8: {}x{} exceeds the {} texel limit",
          width,
          height,
          texture_asset::MAX_DIMENSION
        );
    }

    decoded_image result = {};
    result.width = static_cast<u32>(width);
    result.height = static_cast<u32>(height);
    result.rgba.resize(static_cast<usize>(result.width) * result.height * 4);
    std::memcpy(result.rgba.data(), pixels.get(), result.rgba.size());
    return result;
}

core::result<detail::decoded_hdr_image> conjure::renderer::detail::decode_hdr_rgb(
  std::span<const std::byte> encoded,
  core::jobs::job_system *jobs
) {
    if (is_jpeg_xl(encoded)) {
        return decode_jpeg_xl_rgb_float(encoded, jobs);
    }
    if (encoded.empty()) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "decode_hdr_rgb: no data");
    }
    if (too_large(encoded)) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "decode_hdr_rgb: file larger than 2 GiB");
    }
    if (is_radiance(encoded)) {
        return decode_radiance(encoded, "decode_hdr_rgb");
    }
    CONJURE_TRY(check_header_size(encoded, "decode_hdr_rgb"));

    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<float, stb_deleter> pixels(stbi_loadf_from_memory(
      reinterpret_cast<const stbi_uc *>(encoded.data()),
      static_cast<int>(encoded.size()),
      &width,
      &height,
      &channels,
      3
    ));
    if (pixels == nullptr || width <= 0 || height <= 0) {
        return image_loader_decode_failure();
    }
    // The header check above covers every format stb can describe; this one stays as the backstop.
    if (exceeds_texel_limit(width, height)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "decode_hdr_rgb: {}x{} exceeds the {} texel limit",
          width,
          height,
          texture_asset::MAX_DIMENSION
        );
    }

    decoded_hdr_image result = {};
    result.width = static_cast<u32>(width);
    result.height = static_cast<u32>(height);
    result.rgb.resize(static_cast<usize>(result.width) * result.height * 3);
    std::memcpy(result.rgb.data(), pixels.get(), result.rgb.size() * sizeof(f32));
    return result;
}
