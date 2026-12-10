#pragma once

#include "conjure/core/types.h"

#include <cstddef>
#include <span>
#include <string_view>

// Big-endian reads from font data (docs/design/19_ui_system.md 3.1, moved from the editor kit's text code, 04b
// 3.16.2). OpenType stores every number big-endian, and every offset in a font file is data a damaged or hostile file
// controls, so a read that would leave the bytes gives 0 instead of reading past them; in_range() tells a caller that
// must know whether a structure fits. Header-only; the OpenType reader, the font check and the kit's GSUB reader share
// it.

namespace conjure::text {

    /// <summary>
    /// True when 'count' bytes from 'offset' lie inside the data (without overflowing).
    /// </summary>
    [[nodiscard]] inline bool in_range(std::span<const std::byte> data, u64 offset, u64 count) noexcept {
        return offset <= data.size() && count <= data.size() - offset;
    }

    /// <summary>
    /// The byte at 'offset', 0 outside the data.
    /// </summary>
    [[nodiscard]] inline u8 read_u8(std::span<const std::byte> data, u64 offset) noexcept {
        if (offset >= data.size()) {
            return 0;
        }
        return static_cast<u8>(data[offset]);
    }

    /// <summary>
    /// The big-endian u16 at 'offset', 0 when it does not lie inside the data.
    /// </summary>
    [[nodiscard]] inline u16 read_u16(std::span<const std::byte> data, u64 offset) noexcept {
        if (!in_range(data, offset, 2)) {
            return 0;
        }
        return static_cast<u16>((static_cast<u32>(data[offset]) << 8) | static_cast<u32>(data[offset + 1]));
    }

    /// <summary>
    /// The big-endian i16 at 'offset', 0 when it does not lie inside the data.
    /// </summary>
    [[nodiscard]] inline i16 read_i16(std::span<const std::byte> data, u64 offset) noexcept {
        return static_cast<i16>(read_u16(data, offset));
    }

    /// <summary>
    /// The big-endian u32 at 'offset', 0 when it does not lie inside the data.
    /// </summary>
    [[nodiscard]] inline u32 read_u32(std::span<const std::byte> data, u64 offset) noexcept {
        if (!in_range(data, offset, 4)) {
            return 0;
        }
        return (static_cast<u32>(read_u16(data, offset)) << 16) | static_cast<u32>(read_u16(data, offset + 2));
    }

    /// <summary>
    /// A four-character OpenType tag ("GSUB", "calt", "DFLT") as the u32 the font stores.
    /// </summary>
    [[nodiscard]] constexpr u32 opentype_tag(std::string_view name) noexcept {
        u32 tag = 0;
        for (const char character : name) {
            tag = (tag << 8) | static_cast<u8>(character);
        }
        return tag;
    }
}
