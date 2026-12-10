#include "conjure/testing/doctest.h"

#include "conjure/text/byte_reader.h"

#include "conjure/core/types.h"

#include <cstddef>
#include <vector>

// byte_reader.h (docs/design/19_ui_system.md 3.1; moved from the editor kit's text code): big-endian reads that give
// 0 rather than leave the data, and OpenType tags.

using namespace conjure;
using namespace conjure::text;

TEST_SUITE("text/byte_reader") {
    TEST_CASE("byte_reader - big-endian reads give 0 outside the data") {
        const std::vector<std::byte> data = {std::byte{0x12}, std::byte{0x34}, std::byte{0x56}, std::byte{0x78}};
        CHECK(read_u8(data, 0) == 0x12);
        CHECK(read_u16(data, 0) == 0x1234);
        CHECK(read_u32(data, 0) == 0x12345678u);
        CHECK(read_i16(std::vector<std::byte>{std::byte{0xFF}, std::byte{0xFE}}, 0) == -2);
        CHECK(read_u8(data, 4) == 0);
        CHECK(read_u16(data, 3) == 0);
        CHECK(read_u32(data, 1) == 0);
        CHECK(in_range(data, 0, 4));
        CHECK_FALSE(in_range(data, 1, 4));
        CHECK_FALSE(in_range(data, 5, 0));
        CHECK_FALSE(in_range(data, 2, ~u64{0}));
        CHECK(opentype_tag("GSUB") == 0x47535542u);
    }

    TEST_CASE("byte_reader - every read at the last bytes and one past them") {
        const std::vector<std::byte> data = {std::byte{0x80}, std::byte{0x01}, std::byte{0x02}};
        CHECK(read_u8(data, 2) == 0x02);
        CHECK(read_u8(data, 3) == 0);
        CHECK(read_u16(data, 1) == 0x0102);
        CHECK(read_u16(data, 2) == 0);
        CHECK(read_i16(data, 0) == static_cast<i16>(-32767));
        CHECK(read_u32(data, 0) == 0);
        CHECK(read_u8(data, ~u64{0}) == 0);
        CHECK(read_u16(data, ~u64{0}) == 0);
        CHECK(in_range(data, 3, 0));
        CHECK(in_range(std::vector<std::byte>{}, 0, 0));
        static_assert(opentype_tag("calt") == 0x63616C74u);
        static_assert(opentype_tag("") == 0);
    }
}
