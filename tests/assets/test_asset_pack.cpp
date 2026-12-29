#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/temp_directory.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_source.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    // On-disk offsets (docs/design/05_assets.md 2.10): magic, three u32 and four u64 put contentHash
    // at 48 in the header; the first TOC entry starts at 64 with blobOffset at +32 and blobSize at +40.
    constexpr usize CONTENT_HASH_OFFSET = 48;
    constexpr usize HEADER_FLAGS_OFFSET = 8;
    constexpr usize HEADER_PADDING_OFFSET = CONTENT_HASH_OFFSET + 8;
    constexpr usize FIRST_BLOB_OFFSET = 64 + 32;
    constexpr usize FIRST_BLOB_SIZE = 64 + 40;
    constexpr usize FIRST_NAME_RANGE = 64 + 64;   // nameOffset (u32), then nameLength (u32)

    void poke_u64(std::vector<std::byte> &bytes, usize offset, u64 value) {
        for (usize index = 0; index < 8; ++index) {
            bytes[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xFF);
        }
    }

    /// <summary>
    /// Re-signs a patched pack so only the table validation can reject it.
    /// </summary>
    void resign(std::vector<std::byte> &bytes) {
        const std::span<const std::byte> body(bytes.data() + pack_header::SIZE, bytes.size() - pack_header::SIZE);
        poke_u64(bytes, CONTENT_HASH_OFFSET, hash_bytes(body));
    }

    pack_writer make_writer(u32 count, bool duplicatePayloads = false) {
        pack_writer writer = {};
        // Added in reverse so sorting is observable.
        for (u32 index = count; index > 0; --index) {
            const std::string content = duplicatePayloads ? "same" : "content " + std::to_string(index);
            std::vector<asset_id> dependencies = {};
            if (index > 1) {
                dependencies.push_back(test_id(index - 1));
            }
            CONJURE_REQUIRE_OK(
              writer.add(
                make_test_blob(test_id(index), content, dependencies),
                "assets://item" + std::to_string(index) + ".ta"
              )
            );
        }
        return writer;
    }

    constexpr u32 LAYOUT_ENTRIES = 120;

    /// <summary>
    /// The payload of entry 'index' of the layout set: lengths that are no multiple of the payload alignment,
    /// some empty, and every fourth one a repeat of an earlier entry's, so a repeat sits next to its first copy
    /// in uuid order for some entries and far from it for others.
    /// </summary>
    std::string layout_content(u32 index) {
        if (index % 11 == 0) {
            return {};
        }
        if (index % 4 == 0) {
            return layout_content(index % 9 + 1);
        }
        return std::string((index * 37) % 97, static_cast<char>('a' + index % 26)) + std::to_string(index);
    }

    /// <summary>
    /// Names of different lengths; every thirteenth entry has none, as an asset without a path has.
    /// </summary>
    std::string layout_name(u32 index) {
        if (index % 13 == 0) {
            return {};
        }
        return "assets://layout/" + std::string(index % 5, 'x') + std::to_string(index) + ".ta";
    }

    std::vector<asset_id> layout_dependencies(u32 index) {
        std::vector<asset_id> dependencies = {};
        if (index > 1) {
            dependencies.push_back(test_id(index - 1));
        }
        if (index > 2 && index % 3 == 0) {
            dependencies.push_back(test_id(index - 2));
        }
        std::sort(dependencies.begin(), dependencies.end());
        return dependencies;
    }

    pack_writer make_layout_writer() {
        pack_writer writer = {};
        for (u32 step = 0; step < LAYOUT_ENTRIES; ++step) {
            const u32 index = (step * 7) % LAYOUT_ENTRIES + 1;   // every entry once, out of uuid order
            CONJURE_REQUIRE_OK(
              writer.add(
                make_test_blob(test_id(index), layout_content(index), layout_dependencies(index)),
                layout_name(index)
              )
            );
        }
        return writer;
    }

    /// <summary>
    /// 'count' different payloads of 'payloadBytes' each: a pack whose payloads are far larger than its tables.
    /// </summary>
    pack_writer make_large_writer(u32 count, usize payloadBytes) {
        pack_writer writer = {};
        for (u32 index = 1; index <= count; ++index) {
            const std::string content = std::to_string(1000 + index) + std::string(payloadBytes - 4, 'p');
            CONJURE_REQUIRE_OK(
              writer.add(make_test_blob(test_id(index), content), "assets://big" + std::to_string(index) + ".ta")
            );
        }
        return writer;
    }
}

TEST_SUITE("assets/asset_pack") {

    TEST_CASE("pack_writer - a large payload yields during hashing and writing without changing the pack") {
        const conjure::testing::temp_directory folder("pack_pieces");
        core::vfs::native_file_system files(folder.path());
        const pack_writer writer = make_large_writer(1, 3 * MIB);
        pack_stats stats = {};
        const auto expected = writer.build(stats);
        u64 previous = 0;
        const auto wrote = writer.write_in_pieces(files, "out/game.cpak", [&](u64 done, u64 total) {
            CHECK(total == expected.size() * 2);
            CHECK(done >= previous);
            CHECK(done - previous <= MIB);
            previous = done;
            return true;
        });
        CONJURE_REQUIRE_OK(wrote);
        CHECK(previous == 2 * expected.size());
        CHECK(wrote->contentHash == stats.contentHash);
        const auto actual = files.read_file("out/game.cpak");
        CONJURE_REQUIRE_OK(actual);
        CHECK(actual.value() == expected);
    }

    TEST_CASE("pack_writer - cancelling before the last piece leaves the earlier pack and no temporary") {
        const conjure::testing::temp_directory folder("pack_interrupt");
        core::vfs::native_file_system files(folder.path());
        constexpr std::string_view PATH = "out/game.cpak";
        CONJURE_REQUIRE_OK(files.write_text_file(PATH, "earlier"));
        const auto writer = make_large_writer(1, 3 * 1024 * 1024);
        const auto interrupted = writer.write_in_pieces(files, PATH, [](u64 done, u64 total) {
            return done <= total / 2;
        });
        CONJURE_CHECK_ERROR(interrupted, core::error_code::CANCELLED);
        CHECK_FALSE(files.exists("out/game.cpak.tmp"));
        CHECK(files.read_text_file(PATH).value_or("") == "earlier");
    }

    TEST_CASE("pack_writer - add verifies the payload hash and rejects duplicate uuids") {
        pack_writer writer = {};
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(1), "a"), "assets://a.ta"));
        CONJURE_CHECK_ERROR(
          writer.add(make_test_blob(test_id(1), "b"), "assets://b.ta"),
          core::error_code::ALREADY_EXISTS
        );
        cooked_blob corrupt = make_test_blob(test_id(2), "c");
        corrupt.payload.push_back(std::byte{1});
        CONJURE_CHECK_ERROR(writer.add(std::move(corrupt), "assets://c.ta"), assets_error::CACHE_CORRUPT);
        CHECK(writer.size() == 1);
    }

    TEST_CASE("pack - writer/reader round trip with a sorted TOC, names and dependencies") {
        core::vfs::memory_file_system fileSystem = {};
        const pack_writer writer = make_writer(5);
        core::result<pack_stats> stats = writer.write(fileSystem, "out/content.cpak");
        CONJURE_REQUIRE_OK(stats);
        CHECK(stats.value().entryCount == 5);
        CHECK(stats.value().duplicatesRemoved == 0);
        CHECK_FALSE(fileSystem.exists("out/content.cpak.tmp"));

        pack_reader reader = {};
        CHECK_FALSE(reader.is_open());
        CONJURE_REQUIRE_OK(reader.open(fileSystem, "out/content.cpak"));
        CHECK(reader.is_open());
        CHECK(reader.content_hash() == stats.value().contentHash);
        CHECK(reader.header().entryCount == 5);
        REQUIRE(reader.toc().size() == 5);
        for (usize index = 1; index < reader.toc().size(); ++index) {
            CHECK(reader.toc()[index - 1].id < reader.toc()[index].id);
        }

        for (u32 index = 1; index <= 5; ++index) {
            CAPTURE(index);
            const pack_toc_entry *entry = reader.find(test_id(index));
            REQUIRE(entry != nullptr);
            CHECK(entry->type == asset_type_traits<test_asset>::id());
            CHECK(entry->blobOffset % 16 == 0);
            CHECK(reader.name_of(*entry) == "assets://item" + std::to_string(index) + ".ta");
            CHECK(reader.find_by_name("assets://item" + std::to_string(index) + ".ta") == entry);
            core::result<cooked_blob> blob = reader.read(*entry);
            CONJURE_REQUIRE_OK(blob);
            CHECK(text_of(blob.value().payload) == "content " + std::to_string(index));
            CHECK(blob.value().header.id == test_id(index));
            CHECK(blob.value().header.payloadHash == entry->payloadHash);
            if (index > 1) {
                REQUIRE(blob.value().dependencies.size() == 1);
                CHECK(blob.value().dependencies[0] == test_id(index - 1));
                CHECK(reader.dependencies_of(*entry).size() == 1);
            } else {
                CHECK(blob.value().dependencies.empty());
            }
        }
        CHECK(reader.find(test_id(42)) == nullptr);
        CHECK(reader.find_by_name("assets://nope.ta") == nullptr);
    }

    TEST_CASE("pack_writer - identical payloads are stored once") {
        core::vfs::memory_file_system fileSystem = {};
        const pack_writer writer = make_writer(4, true);
        pack_stats stats = {};
        const std::vector<std::byte> bytes = writer.build(stats);
        CHECK(stats.duplicatesRemoved == 3);
        CHECK(stats.entryCount == 4);

        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open_bytes(bytes));
        const u64 offset = reader.toc()[0].blobOffset;
        for (const pack_toc_entry &entry : reader.toc()) {
            CHECK(entry.blobOffset == offset);
            CHECK(text_of(reader.read(entry).value().payload) == "same");
        }
        CHECK(bytes.size() == static_cast<usize>(offset) + 4);
    }

    TEST_CASE("pack_writer - writing twice is byte-identical") {
        pack_stats first = {};
        pack_stats second = {};
        const std::vector<std::byte> a = make_writer(6).build(first);
        const std::vector<std::byte> b = make_writer(6).build(second);
        CHECK(a == b);
        CHECK(first.contentHash == second.contentHash);
        CHECK(make_writer(6).build_manifest() == make_writer(6).build_manifest());
    }

    TEST_CASE("pack_writer - a rebuilt pack is byte-identical to the reference layout with duplicated payloads") {
        pack_stats stats = {};
        const std::vector<std::byte> bytes = make_layout_writer().build(stats);
        // Taken from the writer as it was before code sweep F611 changed how it assembles a pack. The content
        // hash covers every byte after the header, and the header's own fields are checked below.
        CHECK(stats.packBytes == 18521);
        CHECK(stats.contentHash == 0xe9a6b32a0fa68371ull);
        CHECK(stats.duplicatesRemoved == 37);
        CHECK(stats.entryCount == LAYOUT_ENTRIES);
        REQUIRE(bytes.size() == stats.packBytes);

        // The same layout from its rules: the tables follow the header without a gap, the payloads start at
        // the next multiple of the alignment, each payload that is new in uuid order goes to the next aligned
        // offset, a repeated one points at its first copy, and every gap is zero.
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open_bytes(bytes));
        const pack_header &header = reader.header();
        REQUIRE(reader.toc().size() == LAYOUT_ENTRIES);
        usize dependencyTotal = 0;
        usize nameBytes = 0;
        for (u32 index = 1; index <= LAYOUT_ENTRIES; ++index) {
            dependencyTotal += layout_dependencies(index).size();
            nameBytes += layout_name(index).size();
        }
        const u64 alignment = pack_header::PAYLOAD_ALIGNMENT;
        CHECK(header.tocOffset == pack_header::SIZE);
        CHECK(header.dependencyTableOffset == pack_header::SIZE + pack_toc_entry::SIZE * LAYOUT_ENTRIES);
        CHECK(header.stringTableOffset == header.dependencyTableOffset + 16 * dependencyTotal);
        CHECK(header.blobsOffset == ((header.stringTableOffset + nameBytes + alignment - 1) & ~(alignment - 1)));

        std::map<std::string, u64> firstCopy = {};   // payload -> where its one copy lies
        u64 cursor = header.stringTableOffset + nameBytes;
        u32 repeats = 0;
        bool gapsAreZero = true;
        for (u32 index = 1; index <= LAYOUT_ENTRIES; ++index) {
            CAPTURE(index);
            const pack_toc_entry &entry = reader.toc()[index - 1];
            REQUIRE(entry.id == test_id(index));
            const std::string content = layout_content(index);
            const auto known = firstCopy.find(content);
            if (known != firstCopy.end()) {
                CHECK(entry.blobOffset == known->second);
                ++repeats;
            } else {
                const u64 offset = (cursor + alignment - 1) & ~(alignment - 1);
                for (u64 gap = cursor; gap < offset; ++gap) {
                    gapsAreZero = gapsAreZero && bytes[static_cast<usize>(gap)] == std::byte{0};
                }
                CHECK(entry.blobOffset == offset);
                firstCopy.emplace(content, offset);
                cursor = offset + content.size();
            }
            CHECK(entry.blobSize == content.size());
            core::result<cooked_blob> blob = reader.read(entry);
            CONJURE_REQUIRE_OK(blob);
            CHECK(text_of(blob.value().payload) == content);
            CHECK(blob.value().dependencies == layout_dependencies(index));
            CHECK(reader.name_of(entry) == layout_name(index));
        }
        CHECK(gapsAreZero);
        CHECK(cursor == bytes.size());   // nothing follows the last payload
        CHECK(repeats == stats.duplicatesRemoved);
    }

    TEST_CASE("regression - code sweep F611 building a pack requests about one copy of its payloads") {
        // 64 different payloads of 16 KiB: about one MiB of content beside a few KiB of tables.
        constexpr u32 COUNT = 64;
        constexpr usize PAYLOAD_BYTES = 16 * 1024;
        const pack_writer writer = make_large_writer(COUNT, PAYLOAD_BYTES);

        pack_stats stats = {};
        const conjure::testing::allocation_scope scope = {};
        const std::vector<std::byte> bytes = writer.build(stats);
        const u64 requested = scope.allocated_bytes();
        REQUIRE(stats.packBytes > u64{COUNT} * PAYLOAD_BYTES);
        CHECK(bytes.size() == stats.packBytes);

        // The writer holds every payload already; the pack it returns is the one more copy a build needs.
        CAPTURE(stats.packBytes);
        CHECK(requested < stats.packBytes + stats.packBytes / 4);
    }

    TEST_CASE("pack_reader - corrupt header, bad content hash and truncated blob are rejected at open") {
        core::vfs::memory_file_system fileSystem = {};
        pack_stats stats = {};
        const std::vector<std::byte> good = make_writer(3).build(stats);
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open_bytes(good));

        std::vector<std::byte> badMagic = good;
        badMagic.at(1) = std::byte{'x'};
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(badMagic), assets_error::PACK_CORRUPT);

        std::vector<std::byte> badVersion = good;
        badVersion.at(4) = std::byte{9};
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(badVersion), assets_error::PACK_CORRUPT);

        std::vector<std::byte> flipped = good;
        std::byte &last = flipped.at(flipped.size() - 1);
        last = static_cast<std::byte>(static_cast<u8>(last) ^ 0x80);
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(flipped), assets_error::PACK_CORRUPT);

        std::vector<std::byte> truncated = good;
        truncated.resize(truncated.size() - 2);
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(truncated), assets_error::PACK_CORRUPT);

        const std::vector<std::byte> tiny(16, std::byte{0});
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(tiny), assets_error::PACK_CORRUPT);

        CONJURE_REQUIRE_OK(fileSystem.write_file("out/bad.cpak", flipped));
        pack_reader fromFile = {};
        CONJURE_CHECK_ERROR(fromFile.open(fileSystem, "out/bad.cpak"), assets_error::PACK_CORRUPT);
        CHECK_FALSE(fromFile.is_open());
        CONJURE_CHECK_ERROR(fromFile.open(fileSystem, "out/missing.cpak"), assets_error::NOT_FOUND);
    }

    TEST_CASE("regression - code sweep F185 non-zero header flags or padding are PACK_CORRUPT") {
        // The content hash covers only what follows the header, so its unused bits are checked on their own.
        pack_stats stats = {};
        const std::vector<std::byte> good = make_writer(2).build(stats);
        CONJURE_REQUIRE_OK(pack_reader().open_bytes(good));

        std::vector<std::byte> flagged = good;
        flagged.at(HEADER_FLAGS_OFFSET) = std::byte{1};
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(flagged), assets_error::PACK_CORRUPT);

        for (usize offset = HEADER_PADDING_OFFSET; offset < pack_header::SIZE; ++offset) {
            CAPTURE(offset);
            std::vector<std::byte> padded = good;
            padded.at(offset) = std::byte{0x40};
            CONJURE_CHECK_ERROR(pack_reader().open_bytes(padded), assets_error::PACK_CORRUPT);
        }
    }

    TEST_CASE("regression - code sweep F185 a pack with one stale entry still loads every other entry") {
        core::vfs::memory_file_system fileSystem = {};
        pack_writer writer = {};
        // Cooked before the type's version changed: the runtime registers test_asset as version 1.
        cooked_blob stale = make_test_blob(test_id(2), "stale");
        stale.header.typeVersion = 2;
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(1), "one"), "assets://one.ta"));
        CONJURE_REQUIRE_OK(writer.add(std::move(stale), "assets://two.ta"));
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(3), "three"), "assets://three.ta"));
        CONJURE_REQUIRE_OK(writer.write(fileSystem, "out/content.cpak"));
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open(fileSystem, "out/content.cpak"));
        CHECK(CONJURE_REQUIRE_NOT_NULL(reader.find(test_id(2))).typeVersion == 2);

        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start(core::jobs::job_system_desc{}));
        {
            asset_manager_desc desc = {};
            desc.jobs = &jobs;
            desc.source = std::make_unique<pack_asset_source>(reader);
            asset_manager manager(std::move(desc));
            register_test_types(manager.types());

            asset_handle one = manager.load(test_id(1));
            asset_handle two = manager.load(test_id(2));
            asset_handle three = manager.load(test_id(3));
            manager.flush();

            CHECK(one.state() == asset_state::LOADED);
            CHECK(three.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(three.get<test_asset>()).content == "three");
            CHECK(two.state() == asset_state::FAILED);
            const core::error &failure = CONJURE_REQUIRE_NOT_NULL(manager.last_error(test_id(2)));
            CHECK(failure.is(assets_error::TYPE_VERSION_MISMATCH));
            CHECK(failure.message().find("version 2") != std::string::npos);
            CHECK(manager.stats().loaded == 2);
            CHECK(manager.stats().failed == 1);
        }
        jobs.stop();
    }

    TEST_CASE("regression - a TOC payload range that wraps past the end of the pack is rejected at open") {
        pack_stats stats = {};
        const std::vector<std::byte> good = make_writer(1).build(stats);
        REQUIRE(good.size() > FIRST_BLOB_SIZE + 8);

        // blobOffset + blobSize wraps to a small value: the sum-form check accepted it and
        // read_range() then copied from a wild address.
        std::vector<std::byte> wrapped = good;
        poke_u64(wrapped, FIRST_BLOB_OFFSET, ~u64{0} - 15);
        poke_u64(wrapped, FIRST_BLOB_SIZE, 32);
        resign(wrapped);
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(wrapped), assets_error::PACK_CORRUPT);

        // A size that runs past the end without wrapping is rejected the same way.
        std::vector<std::byte> tooLong = good;
        poke_u64(tooLong, FIRST_BLOB_SIZE, good.size());
        resign(tooLong);
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(tooLong), assets_error::PACK_CORRUPT);

        // The re-signing itself is sound: the untouched pack still opens after resign().
        std::vector<std::byte> resigned = good;
        resign(resigned);
        CHECK(resigned == good);
        CONJURE_CHECK_OK(pack_reader().open_bytes(resigned));
    }

    TEST_CASE("regression - a pack whose names overlap in its string table is rejected at open") {
        pack_stats stats = {};
        const std::vector<std::byte> good = make_writer(2).build(stats);
        const u64 bothNames = 2 * std::string_view("assets://item1.ta").size();
        const u64 wholeTable = bothNames << 32;   // nameOffset 0 in the low half, nameLength in the high half

        // Both names cover the whole string table. Each range lies inside it, so only their sum shows that
        // they overlap. The writer lays names end to end; a pack made like this one could carry megabytes of
        // names in a few bytes of table, and ordering them took seconds for a pack of two megabytes.
        std::vector<std::byte> overlapping = good;
        poke_u64(overlapping, FIRST_NAME_RANGE, wholeTable);
        poke_u64(overlapping, FIRST_NAME_RANGE + pack_toc_entry::SIZE, wholeTable);
        resign(overlapping);
        CONJURE_CHECK_ERROR(pack_reader().open_bytes(overlapping), assets_error::PACK_CORRUPT);

        // One name of that length beside an entry without a name fits the table, and opens.
        std::vector<std::byte> oneLong = good;
        poke_u64(oneLong, FIRST_NAME_RANGE, wholeTable);
        poke_u64(oneLong, FIRST_NAME_RANGE + pack_toc_entry::SIZE, 0);
        resign(oneLong);
        CONJURE_CHECK_OK(pack_reader().open_bytes(oneLong));
    }

    TEST_CASE("regression - code sweep F315 opening a pack keeps its tables in memory and none of its payloads") {
        // 30 payloads of 30 KiB: a pack of about three and a half chunks, with tables of a few KiB.
        constexpr u32 COUNT = 30;
        constexpr usize PAYLOAD_BYTES = 30 * 1024;
        core::vfs::memory_file_system fileSystem = {};
        probe_file_system probe(fileSystem);
        const pack_writer writer = make_large_writer(COUNT, PAYLOAD_BYTES);
        core::result<pack_stats> stats = writer.write(fileSystem, "out/content.cpak");
        CONJURE_REQUIRE_OK(stats);
        const u64 packBytes = stats.value().packBytes;
        REQUIRE(packBytes > 3 * pack_reader::HASH_CHUNK_SIZE);

        // From a file: every byte is still read once for the content hash, but never more than a chunk at a
        // time, so an exported game does not hold its whole pack in memory while it starts.
        {
            pack_reader reader = {};
            CONJURE_REQUIRE_OK(reader.open(probe, "out/content.cpak"));
            CHECK(probe.largest_read("content.cpak") <= pack_reader::HASH_CHUNK_SIZE);
            CHECK(probe.bytes_read("content.cpak") == packBytes);
            CHECK(reader.content_hash() == stats.value().contentHash);
            const pack_toc_entry *last = reader.find(test_id(COUNT));
            REQUIRE(last != nullptr);
            core::result<cooked_blob> blob = reader.read(*last);
            CONJURE_REQUIRE_OK(blob);
            CHECK(blob.value().payload.size() == PAYLOAD_BYTES);
        }

        // From memory: the buffer is hashed where it lies, and only the tables are copied out of it.
        core::result<std::vector<std::byte>> bytes = fileSystem.read_file("out/content.cpak");
        CONJURE_REQUIRE_OK(bytes);
        pack_reader fromMemory = {};
        const conjure::testing::allocation_scope scope = {};
        core::result<void> opened = fromMemory.open_bytes(std::move(bytes).value());
        const u64 requested = scope.allocated_bytes();
        CONJURE_REQUIRE_OK(opened);
        CAPTURE(packBytes);
        CHECK(requested < packBytes / 8);
        CHECK(fromMemory.find(test_id(1)) != nullptr);
    }

    TEST_CASE("pack_reader - a damaged byte in any piece of a large pack file is found at open") {
        constexpr u32 COUNT = 30;
        constexpr usize PAYLOAD_BYTES = 30 * 1024;
        core::vfs::memory_file_system fileSystem = {};
        pack_stats stats = {};
        const std::vector<std::byte> good = make_large_writer(COUNT, PAYLOAD_BYTES).build(stats);
        pack_reader probeReader = {};
        CONJURE_REQUIRE_OK(probeReader.open_bytes(good));
        const usize payloadsStart = static_cast<usize>(probeReader.header().blobsOffset);
        REQUIRE(good.size() > payloadsStart + 3 * pack_reader::HASH_CHUNK_SIZE);

        // One byte in the tables, the first and last byte of the first piece, the first byte of the second
        // piece, one in the middle, and the last byte of the file (in a piece shorter than a chunk).
        const std::array<usize, 6> damaged = {
          pack_header::SIZE + 5,
          payloadsStart,
          payloadsStart + pack_reader::HASH_CHUNK_SIZE - 1,
          payloadsStart + pack_reader::HASH_CHUNK_SIZE,
          payloadsStart + 2 * pack_reader::HASH_CHUNK_SIZE + 12345,
          good.size() - 1,
        };
        for (const usize offset : damaged) {
            CAPTURE(offset);
            std::vector<std::byte> bytes = good;
            bytes[offset] ^= std::byte{0x01};
            CONJURE_REQUIRE_OK(fileSystem.write_file("out/damaged.cpak", bytes));
            pack_reader fromFile = {};
            CONJURE_CHECK_ERROR(fromFile.open(fileSystem, "out/damaged.cpak"), assets_error::PACK_CORRUPT);
            CHECK_FALSE(fromFile.is_open());
            pack_reader fromMemory = {};
            CONJURE_CHECK_ERROR(fromMemory.open_bytes(std::move(bytes)), assets_error::PACK_CORRUPT);
        }

        // The undamaged file opens, and a file that ends inside a piece is refused.
        CONJURE_REQUIRE_OK(fileSystem.write_file("out/good.cpak", good));
        pack_reader whole = {};
        CONJURE_REQUIRE_OK(whole.open(fileSystem, "out/good.cpak"));
        const std::span<const std::byte> shortened = std::span<const std::byte>(good).first(good.size() - 1000);
        CONJURE_REQUIRE_OK(fileSystem.write_file("out/short.cpak", shortened));
        pack_reader truncated = {};
        CONJURE_CHECK_ERROR(truncated.open(fileSystem, "out/short.cpak"), assets_error::PACK_CORRUPT);
    }

    TEST_CASE("pack_reader - find_by_name answers as a search of the entries in uuid order does") {
        pack_writer writer = make_layout_writer();
        // A name that two entries carry: one after its first holder in uuid order, one before it.
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(500), "late"), layout_name(7)));
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(0), "early"), layout_name(50)));
        pack_stats stats = {};
        pack_reader opened = {};
        CONJURE_REQUIRE_OK(opened.open_bytes(writer.build(stats)));
        // The lookup must not hang on where the reader object lies: a moved reader answers the same.
        const pack_reader reader = std::move(opened);

        for (u32 index = 1; index <= LAYOUT_ENTRIES; ++index) {
            CAPTURE(index);
            const std::string name = layout_name(index);
            if (name.empty() || index == 50) {
                continue;
            }
            const pack_toc_entry *entry = reader.find_by_name(name);
            REQUIRE(entry != nullptr);
            CHECK(entry->id == test_id(index));
            CHECK(reader.find_by_name(name + "x") == nullptr);
            CHECK(reader.find_by_name(name.substr(0, name.size() - 1)) == nullptr);
        }
        REQUIRE(reader.find_by_name(layout_name(7)) != nullptr);
        CHECK(reader.find_by_name(layout_name(7))->id == test_id(7));     // not the later entry 500
        REQUIRE(reader.find_by_name(layout_name(50)) != nullptr);
        CHECK(reader.find_by_name(layout_name(50))->id == test_id(0));    // the first in uuid order
        CHECK(reader.find_by_name("") == nullptr);                        // entries without a name have none
        CHECK(reader.find_by_name("assets://nope.ta") == nullptr);
        CHECK(pack_reader().find_by_name(layout_name(7)) == nullptr);     // a reader that is not open
    }

    TEST_CASE("pack_reader - an empty pack opens and finds nothing") {
        pack_stats stats = {};
        const std::vector<std::byte> bytes = pack_writer().build(stats);
        CHECK(stats.entryCount == 0);
        CHECK(bytes.size() == pack_header::SIZE);
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open_bytes(bytes));
        CHECK(reader.toc().empty());
        CHECK(reader.find(test_id(1)) == nullptr);
    }

    TEST_CASE("regression - linux sanitize: an entry with an empty payload reads back from memory and from a file") {
        // An empty payload is an empty destination span whose data() is null: copying its zero bytes
        // with memcpy was undefined behaviour that UBSan reports.
        pack_writer writer = {};
        CONJURE_REQUIRE_OK(writer.add(make_test_blob(test_id(1), ""), "assets://empty.ta"));
        pack_stats stats = {};
        std::vector<std::byte> bytes = writer.build(stats);
        core::vfs::memory_file_system fileSystem = {};
        CONJURE_REQUIRE_OK(writer.write(fileSystem, "out/empty.cpak"));

        pack_reader fromBytes = {};
        CONJURE_REQUIRE_OK(fromBytes.open_bytes(std::move(bytes)));
        pack_reader fromFile = {};
        CONJURE_REQUIRE_OK(fromFile.open(fileSystem, "out/empty.cpak"));
        const std::array<const pack_reader *, 2> readers = {&fromBytes, &fromFile};
        for (const pack_reader *reader : readers) {
            const pack_toc_entry *entry = reader->find(test_id(1));
            REQUIRE(entry != nullptr);
            CHECK(entry->blobSize == 0);
            core::result<cooked_blob> blob = reader->read(*entry);
            CONJURE_REQUIRE_OK(blob);
            CHECK(blob.value().payload.empty());
            CHECK(blob.value().header.id == test_id(1));
        }
    }

    TEST_CASE("pack_writer - the manifest lists every entry sorted by uuid with its fields") {
        const pack_writer writer = make_writer(3);
        const std::string manifest = writer.build_manifest();
        CHECK(manifest.back() == '\n');
        core::result<core::json::document> parsed = core::json::document::parse(manifest);
        CONJURE_REQUIRE_OK(parsed);
        const core::json::value root = parsed.value().root();
        REQUIRE(root.is_array());
        REQUIRE(root.size() == 3);

        std::vector<asset_id> ids = {};
        for (const core::json::value item : root) {
            CHECK(item["name"].is_string());
            CHECK(item["type"].is_string());
            CHECK(item["hash"].is_string());
            CHECK(item["size"].is_integer());
            CHECK(item["dependencies"].is_array());
            const std::optional<core::uuid> id = core::uuid::parse(item["uuid"].as_string());
            REQUIRE(id.has_value());
            ids.push_back(*id);
        }
        CHECK(ids[0] < ids[1]);
        CHECK(ids[1] < ids[2]);

        core::vfs::memory_file_system fileSystem = {};
        CONJURE_REQUIRE_OK(writer.write_manifest(fileSystem, "out/manifest.json"));
        core::result<std::string> written = fileSystem.read_text_file("out/manifest.json");
        CONJURE_REQUIRE_OK(written);
        CHECK(written.value() == manifest);
    }

    TEST_CASE("pack_reader - read on a closed reader fails") {
        const pack_reader reader = {};
        CONJURE_CHECK_ERROR(reader.read(pack_toc_entry{}), assets_error::PACK_CORRUPT);
    }
}
