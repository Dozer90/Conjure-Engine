#include "conjure/assets/asset_pack.h"
#include "assets/binary_io.h"
#include "assets/fnv1a.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

namespace {
    constexpr usize PACK_PIECE_BYTES = 1024 * 1024;
    constexpr std::string_view ASSET_PACK_TEMPORARY_SUFFIX = ".tmp";

    core::error corrupt(std::string message) {
        return core::make_error(assets_error::PACK_CORRUPT, std::move(message));
    }

    /// <summary>
    /// True when [offset, offset + length) lies inside [0, size). Written in subtraction form so
    /// a corrupt TOC entry cannot wrap the sum past the end of the file: the reader is the
    /// runtime's trust boundary for packs and must not rely on the content hash alone.
    /// </summary>
    constexpr bool range_fits(u64 offset, u64 length, u64 size) noexcept {
        return offset <= size && length <= size - offset;
    }

    /// <summary>
    /// The next multiple of the payload alignment at or after 'offset'.
    /// </summary>
    constexpr u64 payload_aligned(u64 offset) noexcept {
        return (offset + (pack_header::PAYLOAD_ALIGNMENT - 1)) & ~u64{pack_header::PAYLOAD_ALIGNMENT - 1};
    }

    core::error asset_pack_io_error(std::string_view what, std::string_view path, const core::error &cause) {
        return core::make_error(
          assets_error::IO_ERROR,
          std::format("cannot {} '{}': {}", what, path, cause.message())
        );
    }

    std::vector<std::byte> asset_pack_to_bytes(std::string_view text) {
        std::vector<std::byte> bytes(text.size());
        for (usize index = 0; index < text.size(); ++index) {
            bytes[index] = static_cast<std::byte>(text[index]);
        }
        return bytes;
    }

    core::result<void> write_atomically(
      core::vfs::file_system &fileSystem,
      std::string_view path,
      std::span<const std::byte> bytes,
      const pack_writer::progress_fn &progress = {}
    ) {
        const std::string temporary = std::string(path) + std::string(ASSET_PACK_TEMPORARY_SUFFIX);
        const auto report = [&](usize count) {
            return progress(bytes.size() + count, bytes.size() * 2);
        };
        auto *native = dynamic_cast<core::vfs::native_file_system *>(&fileSystem);
        const bool inPieces = native != nullptr && progress;
        const auto written = inPieces ? native->write_file_in_pieces(temporary, bytes, PACK_PIECE_BYTES, report) :
                                        fileSystem.write_file(temporary, bytes);
        if (!written.has_value()) {
            if (written.get_error().is(core::error_code::CANCELLED)) {
                static_cast<void>(fileSystem.remove(temporary));
                return written.get_error();
            }
            return asset_pack_io_error("write", temporary, written.get_error());
        }
        if (!inPieces && progress && !report(bytes.size())) {
            static_cast<void>(fileSystem.remove(temporary));
            return core::error(core::error_code::CANCELLED, "stopped writing the pack");
        }
        core::result<void> renamed = fileSystem.rename(temporary, path);
        if (!renamed.has_value()) {
            static_cast<void>(fileSystem.remove(temporary));
            return asset_pack_io_error("rename", path, renamed.get_error());
        }
        return core::status::success();
    }

    void write_toc_entry(detail::byte_writer &out, const pack_toc_entry &entry) {
        out.uuid_value(entry.id);
        out.u64_value(static_cast<u64>(entry.type));
        out.u32_value(entry.typeVersion);
        out.u32_value(entry.flags);
        out.u64_value(entry.blobOffset);
        out.u64_value(entry.blobSize);
        out.u64_value(entry.payloadHash);
        out.u32_value(entry.dependencyStart);
        out.u32_value(entry.dependencyCount);
        out.u32_value(entry.nameOffset);
        out.u32_value(entry.nameLength);
    }

    bool read_toc_entry(detail::byte_reader &in, pack_toc_entry &entry) {
        u64 type = 0;
        bool ok = in.uuid_value(entry.id);
        ok = ok && in.u64_value(type);
        ok = ok && in.u32_value(entry.typeVersion);
        ok = ok && in.u32_value(entry.flags);
        ok = ok && in.u64_value(entry.blobOffset);
        ok = ok && in.u64_value(entry.blobSize);
        ok = ok && in.u64_value(entry.payloadHash);
        ok = ok && in.u32_value(entry.dependencyStart);
        ok = ok && in.u32_value(entry.dependencyCount);
        ok = ok && in.u32_value(entry.nameOffset);
        ok = ok && in.u32_value(entry.nameLength);
        entry.type = static_cast<asset_type_id>(type);
        return ok;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// pack_writer

pack_writer::pack_writer() {}

pack_writer::~pack_writer() {}

core::result<void> pack_writer::add(cooked_blob blob, std::string_view assetPath) {
    const u64 actualHash = hash_bytes(blob.payload);
    if (actualHash != blob.header.payloadHash || blob.header.payloadSize != blob.payload.size()) {
        return core::make_error(
          assets_error::CACHE_CORRUPT,
          std::format("blob {} payload does not match its header", blob.header.id)
        );
    }
    if (!mIds.insert(blob.header.id).second) {
        return core::error(
          core::error_code::ALREADY_EXISTS,
          std::format("blob {} was already added", blob.header.id)
        );
    }
    mEntries.push_back(entry{std::move(blob), std::string(assetPath)});
    return core::status::success();
}

std::vector<std::byte> pack_writer::build(pack_stats &outStats) const {
    return assemble(outStats, {});
}

std::vector<std::byte> pack_writer::assemble(pack_stats &outStats, const progress_fn &progress) const {
    std::vector<const entry *> sorted = {};
    sorted.reserve(mEntries.size());
    for (const entry &item : mEntries) {
        sorted.push_back(&item);
    }
    std::sort(sorted.begin(), sorted.end(), [](const entry *a, const entry *b) {
        return a->blob.header.id < b->blob.header.id;
    });

    // The layout is decided first and the bytes are written second. Every offset follows from sizes alone,
    // so the pack is assembled once, in a buffer of its final size, beside the blobs this writer holds
    // (code sweep F611: it was built in three stages, each a copy of every payload).

    // Tables: dependency ids and names in TOC order.
    std::vector<pack_toc_entry> toc = {};
    toc.reserve(sorted.size());
    usize dependencyTotal = 0;
    usize nameBytes = 0;
    for (const entry *item : sorted) {
        pack_toc_entry tocEntry = {};
        tocEntry.id = item->blob.header.id;
        tocEntry.type = item->blob.header.type;
        tocEntry.typeVersion = item->blob.header.typeVersion;
        tocEntry.flags = item->blob.header.flags;
        tocEntry.blobSize = item->blob.payload.size();
        tocEntry.payloadHash = item->blob.header.payloadHash;
        tocEntry.dependencyStart = static_cast<u32>(dependencyTotal);
        tocEntry.dependencyCount = static_cast<u32>(item->blob.dependencies.size());
        dependencyTotal += item->blob.dependencies.size();
        tocEntry.nameOffset = static_cast<u32>(nameBytes);
        tocEntry.nameLength = static_cast<u32>(item->assetPath.size());
        nameBytes += item->assetPath.size();
        toc.push_back(tocEntry);
    }

    const u64 tocOffset = pack_header::SIZE;
    const u64 dependencyTableOffset = tocOffset + u64{pack_toc_entry::SIZE} * toc.size();
    const u64 stringTableOffset = dependencyTableOffset + u64{16} * dependencyTotal;
    const u64 blobsOffset = payload_aligned(stringTableOffset + nameBytes);

    // Payload placement: identical payloads (same hash, size and bytes) share one copy, the first in TOC
    // order. The placed payloads of one hash form a chain in that order, so a payload is compared with those
    // alone and the first equal one is the one a search of every placed payload would find.
    constexpr u32 NO_ENTRY = std::numeric_limits<u32>::max();
    core::flat_hash_map<u64, u32> firstWithHash = {};        // payload hash -> the first placed entry with it
    firstWithHash.reserve(sorted.size());
    std::vector<u32> nextWithHash(sorted.size(), NO_ENTRY);   // placed entry -> the next placed one of its hash
    std::vector<u32> placed = {};                             // the entries whose payload is written, in order
    placed.reserve(sorted.size());
    u64 packEnd = blobsOffset;
    u32 duplicates = 0;
    for (u32 index = 0; index < sorted.size(); ++index) {
        const std::vector<std::byte> &payload = sorted[index]->blob.payload;
        const auto [first, isFirstWithHash] = firstWithHash.try_emplace(toc[index].payloadHash, index);
        u32 lastWithHash = NO_ENTRY;
        bool reused = false;
        if (!isFirstWithHash) {
            for (u32 candidate = first->second; candidate != NO_ENTRY; candidate = nextWithHash[candidate]) {
                if (sorted[candidate]->blob.payload == payload) {
                    toc[index].blobOffset = toc[candidate].blobOffset;
                    reused = true;
                    break;
                }
                lastWithHash = candidate;
            }
        }
        if (reused) {
            ++duplicates;
            continue;
        }
        if (lastWithHash != NO_ENTRY) {
            nextWithHash[lastWithHash] = index;
        }
        toc[index].blobOffset = payload_aligned(packEnd);
        packEnd = toc[index].blobOffset + payload.size();
        placed.push_back(index);
    }

    // The body, written in place after room for the header. Growing inside the reserved size fills with
    // zeros, which is the padding before the first payload and between payloads.
    std::vector<std::byte> pack = {};
    pack.reserve(static_cast<usize>(packEnd));
    pack.resize(pack_header::SIZE);
    detail::byte_writer out(pack);
    for (const pack_toc_entry &tocEntry : toc) {
        write_toc_entry(out, tocEntry);
    }
    for (const entry *item : sorted) {
        for (const asset_id &dependency : item->blob.dependencies) {
            out.uuid_value(dependency);
        }
    }
    for (const entry *item : sorted) {
        out.chars(std::span<const char>(item->assetPath.data(), item->assetPath.size()));
    }
    pack.resize(static_cast<usize>(blobsOffset));
    // Hash each complete piece as soon as it is in place. Count the header once but leave it out of the hash.
    usize hashed = 0;
    u64 hash = detail::FNV1A64_OFFSET_BASIS;
    const auto consume = [&](bool last) {
        while (hashed < pack.size() && (last || pack.size() - hashed >= PACK_PIECE_BYTES)) {
            const usize end = hashed + std::min(PACK_PIECE_BYTES, pack.size() - hashed);
            const usize begin = std::max<usize>(hashed, pack_header::SIZE);
            hash = detail::fnv1a64_bytes(std::span<const std::byte>(pack).subspan(begin, end - begin), hash);
            hashed = end;
            if (progress && !progress(hashed, 2 * packEnd)) {
                return false;
            }
        }
        return true;
    };
    for (const u32 index : placed) {
        pack.resize(static_cast<usize>(toc[index].blobOffset));
        std::span<const std::byte> remaining(sorted[index]->blob.payload);
        while (!remaining.empty()) {
            const usize count = std::min(remaining.size(), PACK_PIECE_BYTES);
            out.bytes(remaining.first(count));
            remaining = remaining.subspan(count);
            if (!consume(false)) {
                return {};
            }
        }
    }
    if (!consume(true)) {
        return {};
    }
    CONJURE_ASSERT(pack.size() == packEnd, "pack_writer::build wrote {} of {} bytes", pack.size(), packEnd);

    // Everything after the header is hashed; the header is written last, over the room left for it.
    pack_header header = {};
    header.formatVersion = PACK_FORMAT_VERSION;
    header.flags = 0;
    header.entryCount = static_cast<u32>(toc.size());
    header.tocOffset = tocOffset;
    header.dependencyTableOffset = dependencyTableOffset;
    header.stringTableOffset = stringTableOffset;
    header.blobsOffset = blobsOffset;
    header.contentHash = hash;

    std::vector<std::byte> headerBytes = {};
    headerBytes.reserve(pack_header::SIZE);
    detail::byte_writer headerOut(headerBytes);
    headerOut.chars(std::span<const char>(pack_header::MAGIC.data(), pack_header::MAGIC.size()));
    headerOut.u32_value(header.formatVersion);
    headerOut.u32_value(header.flags);
    headerOut.u32_value(header.entryCount);
    headerOut.u64_value(header.tocOffset);
    headerOut.u64_value(header.dependencyTableOffset);
    headerOut.u64_value(header.stringTableOffset);
    headerOut.u64_value(header.blobsOffset);
    headerOut.u64_value(header.contentHash);
    headerOut.align(pack_header::SIZE);
    std::copy(headerBytes.begin(), headerBytes.end(), pack.begin());

    outStats.entryCount = header.entryCount;
    outStats.packBytes = pack.size();
    outStats.duplicatesRemoved = duplicates;
    outStats.contentHash = header.contentHash;
    return pack;
}

core::result<pack_stats> pack_writer::write(core::vfs::file_system &fileSystem, std::string_view packPath) const {
    return write_in_pieces(fileSystem, packPath, {});
}

core::result<pack_stats> pack_writer::write_in_pieces(
  core::vfs::file_system &fileSystem,
  std::string_view packPath,
  const progress_fn &progress
) const {
    pack_stats stats = {};
    const std::vector<std::byte> bytes = assemble(stats, progress);
    if (bytes.empty()) {
        return core::error(core::error_code::CANCELLED, "stopped assembling the pack");
    }
    core::result<void> written = write_atomically(fileSystem, packPath, bytes, progress);
    if (!written.has_value()) {
        return std::move(written).get_error();
    }
    return stats;
}

std::string pack_writer::build_manifest() const {
    std::vector<const entry *> sorted = {};
    sorted.reserve(mEntries.size());
    for (const entry &item : mEntries) {
        sorted.push_back(&item);
    }
    std::sort(sorted.begin(), sorted.end(), [](const entry *a, const entry *b) {
        return a->blob.header.id < b->blob.header.id;
    });

    // Keys are written in sorted order so the text equals the canonical form of the same data.
    core::json::writer out = {};
    out.begin_array();
    for (const entry *item : sorted) {
        out.begin_object();
        out.key("dependencies");
        out.begin_array();
        for (const asset_id &dependency : item->blob.dependencies) {
            out.value(dependency.to_string());
        }
        out.end_array();
        out.key("hash");
        out.value(std::format("{:016x}", item->blob.header.payloadHash));
        out.key("name");
        out.value(item->assetPath);
        out.key("size");
        out.value(static_cast<u64>(item->blob.payload.size()));
        out.key("type");
        out.value(std::format("{:016x}", static_cast<u64>(item->blob.header.type)));
        out.key("uuid");
        out.value(item->blob.header.id.to_string());
        out.end_object();
    }
    out.end_array();
    std::string text = out.finish();
    text.push_back('\n');
    return text;
}

core::result<void> pack_writer::write_manifest(
  core::vfs::file_system &fileSystem,
  std::string_view manifestPath
) const {
    return write_atomically(fileSystem, manifestPath, asset_pack_to_bytes(build_manifest()));
}

/*===========================================================================*/
/*===========================================================================*/
// pack_reader

pack_reader::pack_reader() {}

pack_reader::~pack_reader() {}

core::result<void> pack_reader::open(core::vfs::file_system &fileSystem, std::string_view packPath) {
    core::result<std::unique_ptr<core::vfs::file>> opened = fileSystem.open_read(packPath);
    if (!opened.has_value()) {
        if (opened.get_error().generic_code() == core::error_code::NOT_FOUND) {
            return core::make_error(assets_error::NOT_FOUND, std::format("no pack at '{}'", packPath));
        }
        return asset_pack_io_error("open pack", packPath, opened.get_error());
    }
    mFile = std::move(opened).value();
    mBuffer.clear();
    mFileSize = mFile->size();
    mOpen = false;

    core::result<void> parsed = parse_tables();
    if (!parsed.has_value()) {
        mFile.reset();
        return parsed;
    }
    mOpen = true;
    return core::status::success();
}

core::result<void> pack_reader::open_bytes(std::vector<std::byte> bytes) {
    mFile.reset();
    mBuffer = std::move(bytes);
    mFileSize = mBuffer.size();
    mOpen = false;

    core::result<void> parsed = parse_tables();
    if (!parsed.has_value()) {
        mBuffer.clear();
        return parsed;
    }
    mOpen = true;
    return core::status::success();
}

const pack_toc_entry *pack_reader::find(const asset_id &id) const noexcept {
    const auto found = std::lower_bound(mToc.begin(), mToc.end(), id, [](
      const pack_toc_entry &entry,
      const asset_id &key
    ) {
        return entry.id < key;
    });
    if (found == mToc.end() || found->id != id) {
        return nullptr;
    }
    return &*found;
}

core::result<cooked_blob> pack_reader::read(const pack_toc_entry &entry) const {
    if (!mOpen) {
        return core::make_error(assets_error::PACK_CORRUPT, "pack is not open");
    }
    if (!range_fits(entry.blobOffset, entry.blobSize, mFileSize)) {
        return corrupt(std::format("entry {} points past the end of the pack", entry.id));
    }

    cooked_blob blob = {};
    blob.payload.resize(static_cast<usize>(entry.blobSize));
    core::result<void> read = read_range(entry.blobOffset, blob.payload);
    if (!read.has_value()) {
        return std::move(read).get_error();
    }
    const u64 actualHash = hash_bytes(blob.payload);
    if (actualHash != entry.payloadHash) {
        return corrupt(
          std::format("payload of {} hashes to {:#x}, expected {:#x}", entry.id, actualHash, entry.payloadHash)
        );
    }

    const std::span<const asset_id> dependencies = dependencies_of(entry);
    blob.dependencies.assign(dependencies.begin(), dependencies.end());
    blob.header.formatVersion = COOKED_BLOB_FORMAT_VERSION;
    blob.header.type = entry.type;
    blob.header.typeVersion = entry.typeVersion;
    blob.header.payloadHash = entry.payloadHash;
    blob.header.payloadSize = entry.blobSize;
    blob.header.dependencyCount = entry.dependencyCount;
    blob.header.flags = entry.flags;
    blob.header.id = entry.id;
    return blob;
}

std::span<const asset_id> pack_reader::dependencies_of(const pack_toc_entry &entry) const noexcept {
    if (!range_fits(entry.dependencyStart, entry.dependencyCount, mDependencies.size())) {
        return {};
    }
    return std::span<const asset_id>(mDependencies).subspan(entry.dependencyStart, entry.dependencyCount);
}

std::string_view pack_reader::name_of(const pack_toc_entry &entry) const noexcept {
    if (!range_fits(entry.nameOffset, entry.nameLength, mStrings.size())) {
        return {};
    }
    return std::string_view(mStrings).substr(entry.nameOffset, entry.nameLength);
}

const pack_toc_entry *pack_reader::find_by_name(std::string_view assetPath) const noexcept {
    const auto found = std::lower_bound(mNameOrder.begin(), mNameOrder.end(), assetPath, [this](
      u32 index,
      std::string_view name
    ) {
        return name_of(mToc[index]) < name;
    });
    if (found == mNameOrder.end() || name_of(mToc[*found]) != assetPath) {
        return nullptr;
    }
    return &mToc[*found];
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

core::result<void> pack_reader::read_range(u64 offset, std::span<std::byte> out) const {
    if (mFile == nullptr) {
        if (!range_fits(offset, out.size(), mBuffer.size())) {
            return corrupt("read past the end of the pack buffer");
        }
        // An empty span (the body of an empty pack, an empty payload) may have a null data(), and
        // memcpy with a null pointer is undefined even for zero bytes.
        if (!out.empty()) {
            std::memcpy(out.data(), mBuffer.data() + offset, out.size());
        }
        return core::status::success();
    }
    core::result<usize> read = mFile->read_at(offset, out);
    if (!read.has_value()) {
        return asset_pack_io_error("read pack", "", read.get_error());
    }
    if (read.value() != out.size()) {
        return corrupt("pack is truncated");
    }
    return core::status::success();
}

core::result<void> pack_reader::parse_tables() {
    mToc.clear();
    mDependencies.clear();
    mStrings.clear();
    mNameOrder.clear();
    mHeader = pack_header();

    if (mFileSize < pack_header::SIZE) {
        return corrupt(std::format("pack is {} bytes, shorter than the {} byte header", mFileSize, pack_header::SIZE));
    }

    std::vector<std::byte> headerBytes(pack_header::SIZE);
    core::result<void> headerRead = read_range(0, headerBytes);
    if (!headerRead.has_value()) {
        return headerRead;
    }
    detail::byte_reader in(headerBytes);
    std::array<char, 4> magic = {};
    if (!in.chars(magic) || magic != pack_header::MAGIC) {
        return corrupt("pack magic is not CPAK");
    }
    bool ok = in.u32_value(mHeader.formatVersion);
    ok = ok && in.u32_value(mHeader.flags);
    ok = ok && in.u32_value(mHeader.entryCount);
    ok = ok && in.u64_value(mHeader.tocOffset);
    ok = ok && in.u64_value(mHeader.dependencyTableOffset);
    ok = ok && in.u64_value(mHeader.stringTableOffset);
    ok = ok && in.u64_value(mHeader.blobsOffset);
    ok = ok && in.u64_value(mHeader.contentHash);
    if (!ok) {
        return corrupt("pack header is truncated");
    }
    if (mHeader.formatVersion != PACK_FORMAT_VERSION) {
        return corrupt(
          std::format("pack format version {} is not the supported {}", mHeader.formatVersion, PACK_FORMAT_VERSION)
        );
    }
    // The content hash covers only what follows the header, so the header's unused bits are checked here: no
    // flag is defined yet and the writer zeroes them and the padding (code sweep F185). A reader that let them
    // through could not give them a meaning later without misreading old packs. The padding starts where the
    // field reads above stopped, so a field added to them moves it with no second place to update.
    if (mHeader.flags != 0) {
        return corrupt(std::format("pack header flags {:#x} are not zero", mHeader.flags));
    }
    for (usize offset = in.cursor(); offset < pack_header::SIZE; ++offset) {
        if (headerBytes.at(offset) != std::byte{0}) {
            return corrupt(std::format("pack header padding byte {} is not zero", offset));
        }
    }

    const u64 tocEnd = mHeader.tocOffset + u64{pack_toc_entry::SIZE} * mHeader.entryCount;
    if (mHeader.tocOffset != pack_header::SIZE || tocEnd > mHeader.dependencyTableOffset ||
        mHeader.dependencyTableOffset > mHeader.stringTableOffset || mHeader.stringTableOffset > mHeader.blobsOffset ||
        mHeader.blobsOffset > mFileSize || (mHeader.dependencyTableOffset - tocEnd) != 0 ||
        (mHeader.stringTableOffset - mHeader.dependencyTableOffset) % 16 != 0) {
        return corrupt("pack table offsets are inconsistent");
    }

    // The content hash covers everything after the header, so every byte is read once here. Only the tables
    // stay: a pack in memory is hashed where it lies, and a pack file's payloads pass through the hash a
    // chunk at a time, so opening a pack never holds its content a second time (code sweep F315). Payload
    // reads afterwards are positional. The offsets were checked above, so the tables end inside the file.
    const usize tableBytes = static_cast<usize>(mHeader.blobsOffset - pack_header::SIZE);
    std::vector<std::byte> tableStorage = {};
    std::span<const std::byte> tableSpan = {};
    u64 actualHash = 0;
    if (mFile == nullptr) {
        const std::span<const std::byte> body = std::span<const std::byte>(mBuffer).subspan(pack_header::SIZE);
        tableSpan = body.first(tableBytes);
        actualHash = hash_bytes(body);
    } else {
        tableStorage.resize(tableBytes);
        core::result<void> tablesRead = read_range(pack_header::SIZE, tableStorage);
        if (!tablesRead.has_value()) {
            return tablesRead;
        }
        tableSpan = tableStorage;
        actualHash = hash_bytes(tableSpan);
        const u64 payloadBytes = mFileSize - mHeader.blobsOffset;
        std::vector<std::byte> chunk(static_cast<usize>(std::min<u64>(payloadBytes, HASH_CHUNK_SIZE)));
        for (u64 offset = mHeader.blobsOffset; offset < mFileSize;) {
            const usize count = static_cast<usize>(std::min<u64>(mFileSize - offset, chunk.size()));
            const std::span<std::byte> piece(chunk.data(), count);
            core::result<void> pieceRead = read_range(offset, piece);
            if (!pieceRead.has_value()) {
                return pieceRead;
            }
            actualHash = detail::fnv1a64_bytes(piece, actualHash);
            offset += count;
        }
    }
    if (actualHash != mHeader.contentHash) {
        return corrupt(std::format("pack content hashes to {:#x}, expected {:#x}", actualHash, mHeader.contentHash));
    }

    detail::byte_reader tables(tableSpan);
    mToc.reserve(mHeader.entryCount);
    for (u32 index = 0; index < mHeader.entryCount; ++index) {
        pack_toc_entry entry = {};
        if (!read_toc_entry(tables, entry)) {
            return corrupt("pack TOC is truncated");
        }
        if (index > 0 && !(mToc.back().id < entry.id)) {
            return corrupt("pack TOC is not sorted by uuid");
        }
        mToc.push_back(entry);
    }

    const usize dependencyCount = static_cast<usize>((mHeader.stringTableOffset - mHeader.dependencyTableOffset) / 16);
    mDependencies.reserve(dependencyCount);
    for (usize index = 0; index < dependencyCount; ++index) {
        asset_id dependency = {};
        if (!tables.uuid_value(dependency)) {
            return corrupt("pack dependency table is truncated");
        }
        mDependencies.push_back(dependency);
    }

    const usize stringBytes = static_cast<usize>(mHeader.blobsOffset - mHeader.stringTableOffset);
    std::span<const std::byte> stringSpan = {};
    if (!tables.bytes(stringBytes, stringSpan)) {
        return corrupt("pack string table is truncated");
    }
    mStrings.assign(reinterpret_cast<const char *>(stringSpan.data()), stringSpan.size());
    // The string table is followed by alignment padding up to blobsOffset; names never reach it.
    while (!mStrings.empty() && mStrings.back() == '\0') {
        mStrings.pop_back();
    }

    u64 nameBytes = 0;
    for (const pack_toc_entry &entry : mToc) {
        if (entry.blobOffset < mHeader.blobsOffset || !range_fits(entry.blobOffset, entry.blobSize, mFileSize) ||
            entry.blobOffset % pack_header::PAYLOAD_ALIGNMENT != 0) {
            return corrupt(std::format("entry {} has an invalid payload range", entry.id));
        }
        if (!range_fits(entry.dependencyStart, entry.dependencyCount, mDependencies.size())) {
            return corrupt(std::format("entry {} has an invalid dependency range", entry.id));
        }
        if (!range_fits(entry.nameOffset, entry.nameLength, stringBytes)) {
            return corrupt(std::format("entry {} has an invalid name range", entry.id));
        }
        nameBytes += entry.nameLength;
    }
    // The writer lays the names end to end, so together they fit the table. Names that overlap would let a
    // small pack carry very long ones, and ordering them below would take seconds for a pack of a megabyte.
    if (nameBytes > stringBytes) {
        return corrupt(
          std::format("pack names take {} bytes in a string table of {}, so they overlap", nameBytes, stringBytes)
        );
    }

    // Lookup by name (code sweep F733): the entries that have a name, ordered by it. Entries that share a name
    // keep their TOC order, so the first of them is the one a search of the TOC in uuid order would find.
    // Indices, not views of mStrings: a reader can be moved.
    mNameOrder.reserve(mToc.size());
    for (u32 index = 0; index < mToc.size(); ++index) {
        if (mToc[index].nameLength != 0) {
            mNameOrder.push_back(index);
        }
    }
    std::sort(mNameOrder.begin(), mNameOrder.end(), [this](u32 a, u32 b) {
        const int order = name_of(mToc[a]).compare(name_of(mToc[b]));
        return order != 0 ? order < 0 : a < b;
    });
    return core::status::success();
}
