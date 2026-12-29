#include "engine/game_icon.h"

#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {
    constexpr WORD GROUP = 14;   // RT_GROUP_ICON
    constexpr WORD ICON = 3;     // RT_ICON
    constexpr wchar_t GROUP_NAME[] = L"GLFW_ICON";

    [[nodiscard]] core::error windows_failure(std::string_view action, DWORD code) {
        const std::error_code error(static_cast<int>(code), std::system_category());
        return core::make_error(core::error_code::IO_FAILURE, "{} ({})", action, core::system_error_message(error));
    }

    // One deadline for the entire job. Waiting for Windows to release one file never buys another
    // two seconds on the next file. Check the export's cancellation and stage ownership on either side.
    struct icon_wait {
        core::clock &clock;
        const std::function<bool()> &proceed;
        const f64 deadline = clock.now_seconds() + 2.0;

        [[nodiscard]] core::status retry(std::string_view action, DWORD reason) const {
            const bool held = reason == ERROR_SHARING_VIOLATION || reason == ERROR_ACCESS_DENIED ||
              reason == ERROR_USER_MAPPED_FILE;
            const f64 now = clock.now_seconds();
            if (!held || now >= deadline) {
                return windows_failure(action, reason);
            }
            if (!proceed()) {
                return core::make_error(core::error_code::CANCELLED, "cancelled before waiting for the player");
            }
            clock.sleep_until(std::min(deadline, now + 0.05));
            if (!proceed()) {
                return core::make_error(core::error_code::CANCELLED, "cancelled while waiting for the player");
            }
            return core::status::success();
        }
    };

    enum class signing : u8 { UNKNOWN, SIGNED_FILE, UNSIGNED_FILE };

    template <typename Header>
    [[nodiscard]] bool read_header(HANDLE file, Header &header) {
        DWORD count = 0;
        return ReadFile(file, &header, sizeof(header), &count, nullptr) != 0 && count == sizeof(header);
    }

    template <typename Header>
    [[nodiscard]] signing check_directories(HANDLE file, const IMAGE_FILE_HEADER &coff) {
        Header optional = {};
        if (coff.SizeOfOptionalHeader != sizeof(optional) || !read_header(file, optional) ||
          optional.NumberOfRvaAndSizes != IMAGE_NUMBEROF_DIRECTORY_ENTRIES) {
            return signing::UNKNOWN;
        }
        // This directory holds a file offset, not an RVA. Never try to validate or remove a signature.
        const auto &certificates = optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
        if (certificates.VirtualAddress != 0 || certificates.Size != 0) {
            return signing::SIGNED_FILE;
        }
        // Don't risk discarding an overlay or rewriting a truncated program.
        u64 end = optional.SizeOfHeaders;
        for (WORD i = 0; i < coff.NumberOfSections; ++i) {
            IMAGE_SECTION_HEADER section = {};
            if (!read_header(file, section)) {
                return signing::UNKNOWN;
            }
            end = std::max(end, static_cast<u64>(section.PointerToRawData) + section.SizeOfRawData);
        }
        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(file, &size) || size.QuadPart != static_cast<LONGLONG>(end)) {
            return signing::UNKNOWN;
        }
        return signing::UNSIGNED_FILE;
    }

    [[nodiscard]] signing check_signature(HANDLE file) {
        IMAGE_DOS_HEADER dos = {};
        if (!read_header(file, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
          dos.e_lfanew < static_cast<LONG>(sizeof(dos))) {
            return signing::UNKNOWN;
        }
        LARGE_INTEGER offset = {};
        offset.QuadPart = dos.e_lfanew;
        DWORD signature = 0;
        IMAGE_FILE_HEADER coff = {};
        WORD magic = 0;
        if (!SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) ||
          !read_header(file, signature) || signature != IMAGE_NT_SIGNATURE ||
          !read_header(file, coff) || coff.NumberOfSections == 0 || coff.NumberOfSections > 96 ||
          (coff.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) == 0 || !read_header(file, magic)) {
            return signing::UNKNOWN;
        }
        offset.QuadPart = -static_cast<LONGLONG>(sizeof(magic));
        if (!SetFilePointerEx(file, offset, nullptr, FILE_CURRENT)) {
            return signing::UNKNOWN;
        }
        if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return check_directories<IMAGE_OPTIONAL_HEADER64>(file, coff);
        }
        if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
            return check_directories<IMAGE_OPTIONAL_HEADER32>(file, coff);
        }
        return signing::UNKNOWN;
    }

    // Opening a just-written file can itself report a sharing violation. Ask Windows directly so
    // that an open failure is distinguishable from an uncertain header. Recheck after every wait.
    [[nodiscard]] core::result<HANDLE> begin_update(const std::filesystem::path &candidate, const icon_wait &wait) {
        for (;;) {
            const HANDLE file = CreateFileW(
              candidate.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
            );
            if (file == INVALID_HANDLE_VALUE) {
                CONJURE_TRY(wait.retry("couldn't open the program to check its signature", GetLastError()));
                continue;
            }
            const auto signature = check_signature(file);
            CloseHandle(file);
            if (signature == signing::SIGNED_FILE) {
                return core::make_error(core::error_code::UNSUPPORTED, "the program is signed");
            }
            if (signature != signing::UNSIGNED_FILE) {
                return core::make_error(core::error_code::UNSUPPORTED, "couldn't check the program's signature");
            }
            HANDLE update = BeginUpdateResourceW(candidate.c_str(), FALSE);
            if (update != nullptr) {
                return update;
            }
            CONJURE_TRY(wait.retry("couldn't open the icon resources", GetLastError()));
        }
    }

    using bytes = std::vector<std::byte>;

    // Windows ICO bitmap payload. Height covers both the colour rows and the 1-bit DWORD-aligned AND mask.
    [[nodiscard]] bytes bitmap_icon(const core::image &icon) {
        const u32 side = icon.width();
        BITMAPINFOHEADER header = {};
        header.biSize = sizeof(header);
        header.biWidth = static_cast<LONG>(side);
        header.biHeight = static_cast<LONG>(2 * side);
        header.biPlanes = 1;
        header.biBitCount = 32;
        header.biCompression = BI_RGB;
        const usize mask = sizeof(header) + 4 * side * side;
        const u32 stride = 4 * ((side + 31) / 32);
        bytes data(mask + stride * side);
        std::memcpy(data.data(), &header, sizeof(header));
        for (u32 row = 0; row < side; ++row) {
            for (u32 x = 0; x < side; ++x) {
                const auto colour = icon.pixel(x, side - row - 1);
                const usize offset = sizeof(header) + (row * side + x) * 4;
                data[offset] = static_cast<std::byte>(colour.b);
                data[offset + 1] = static_cast<std::byte>(colour.g);
                data[offset + 2] = static_cast<std::byte>(colour.r);
                data[offset + 3] = static_cast<std::byte>(colour.a);
                if (colour.a == 0) {
                    data[mask + row * stride + x / 8] |= static_cast<std::byte>(0x80u >> (x % 8));
                }
            }
        }
        return data;
    }

    struct icon_resources {
        bytes group = {};
        std::vector<bytes> frames = {};
    };

    // GRPICONDIRENTRY has a 14-byte layout, with a word ID instead of the ICO file's four-byte offset.
    void append_word(bytes &group, u32 value) {
        group.push_back(static_cast<std::byte>(value & 255u));
        group.push_back(static_cast<std::byte>((value >> 8) & 255u));
    }

    [[nodiscard]] core::status write_frames(
      HANDLE update,
      std::span<const core::image> images,
      icon_resources &icons,
      const std::function<bool()> &proceed
    ) {
        if (images.size() != game_icon::SIZES.size()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "incomplete set of icon sizes");
        }
        append_word(icons.group, 0);
        append_word(icons.group, 1);
        append_word(icons.group, static_cast<u32>(images.size() - 1));
        for (usize i = 0; i < images.size(); ++i) {
            const u32 side = game_icon::SIZES[i];
            if (side == 128) {
                continue;   // The same cuts as the editor's ICO. 128 is a window and desktop size.
            }
            if (!proceed()) {
                return core::make_error(core::error_code::CANCELLED, "cancelled the icon update");
            }
            const auto &image = images[i];
            if (image.width() != side || image.height() != side) {
                return core::make_error(core::error_code::INVALID_ARGUMENT, "invalid {} px picture", side);
            }
            auto &data = icons.frames.emplace_back();
            if (side == 256) {
                CONJURE_TRY_ASSIGN(data, image.encode_png());
            } else {
                data = bitmap_icon(image);
            }
            const auto id = static_cast<WORD>(icons.frames.size());
            const auto size = static_cast<DWORD>(data.size());
            if (!UpdateResourceW(update, MAKEINTRESOURCEW(ICON), MAKEINTRESOURCEW(id), 0, data.data(), size)) {
                return windows_failure("couldn't write an icon image", GetLastError());
            }
            append_word(icons.group, (side & 255u) * 257u);
            append_word(icons.group, 0);
            append_word(icons.group, 1);
            append_word(icons.group, 32);
            append_word(icons.group, size);
            append_word(icons.group, size >> 16);
            append_word(icons.group, id);
        }
        if (!UpdateResourceW(
              update, MAKEINTRESOURCEW(GROUP), GROUP_NAME, 0,
              icons.group.data(), static_cast<DWORD>(icons.group.size())
            )) {
            return windows_failure("couldn't write the icon group", GetLastError());
        }
        return core::status::success();
    }

    [[nodiscard]] DWORD resource_error() {
        const DWORD reason = GetLastError();
        return reason == ERROR_SUCCESS ? ERROR_INVALID_DATA : reason;
    }

    [[nodiscard]] DWORD compare_resource(HMODULE module, WORD type, LPCWSTR name, std::span<const std::byte> data) {
        const auto item = FindResourceW(module, name, MAKEINTRESOURCEW(type));
        if (item == nullptr) {
            return resource_error();
        }
        const DWORD size = SizeofResource(module, item);
        if (size == 0) {
            return resource_error();
        }
        if (size != data.size()) {
            return ERROR_INVALID_DATA;
        }
        const auto handle = LoadResource(module, item);
        if (handle == nullptr) {
            return resource_error();
        }
        const void *content = LockResource(handle);
        return content != nullptr && std::memcmp(content, data.data(), data.size()) == 0 ?
          ERROR_SUCCESS : ERROR_INVALID_DATA;
    }

    // Only map resources. Close the mapping before waiting or replacing the player. Byte differences
    // don't use GetLastError: an earlier sharing violation must not turn damaged data into a retry.
    [[nodiscard]] DWORD verify_icons(const std::filesystem::path &candidate, const icon_resources &icons) {
        const auto module = LoadLibraryExW(
          candidate.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE
        );
        if (module == nullptr) {
            return resource_error();
        }
        DWORD reason = compare_resource(module, GROUP, GROUP_NAME, icons.group);
        for (usize i = 0; reason == ERROR_SUCCESS && i < icons.frames.size(); ++i) {
            reason = compare_resource(module, ICON, MAKEINTRESOURCEW(static_cast<WORD>(i + 1)), icons.frames[i]);
        }
        FreeLibrary(module);
        return reason;
    }
}

core::status game_icon::embed(
  const std::filesystem::path &program,
  std::span<const core::image> images,
  const std::function<bool()> &proceed,
  core::clock &clock
) {
    const icon_wait wait = {clock, proceed};
    const auto original = core::native_path(program);
    const auto candidate = core::native_path(program.parent_path().parent_path() / "icon-player.exe");
    CONJURE_TRY_ASSIGN(const auto before, core::vfs::identify_native_file(program));
    icon_resources icons = {};
    for (;;) {
        while (!CopyFileW(original.c_str(), candidate.c_str(), TRUE)) {
            CONJURE_TRY(wait.retry("couldn't make a private copy of the player", GetLastError()));
        }
        CONJURE_TRY_ASSIGN(const auto update, begin_update(candidate, wait));
        const auto written = write_frames(update, images, icons, proceed);
        if (!written) {
            EndUpdateResourceW(update, TRUE);
            return written.get_error();
        }
        if (EndUpdateResourceW(update, FALSE)) {
            break;
        }
        // A failed commit consumes the update handle and may have left partial data. Discard only
        // our private copy outside new/ and start again from the complete player at the same paths.
        CONJURE_TRY(wait.retry("couldn't finish the icon update", GetLastError()));
        while (!DeleteFileW(candidate.c_str())) {
            const DWORD reason = GetLastError();
            if (reason == ERROR_FILE_NOT_FOUND) {
                break;
            }
            CONJURE_TRY(wait.retry("couldn't discard the incomplete icon update", reason));
        }
        icons = {};
    }
    for (;;) {
        if (!proceed()) {
            return core::make_error(core::error_code::CANCELLED, "cancelled before replacing the staged player");
        }
        const DWORD verified = verify_icons(candidate, icons);
        if (verified != ERROR_SUCCESS) {
            CONJURE_TRY(wait.retry("couldn't verify the new icon resources", verified));
            continue;
        }
        CONJURE_TRY_ASSIGN(const auto now, core::vfs::identify_native_file(program));
        if (!before.same_file_and_time(now) || before.changeTime != now.changeTime) {
            return core::make_error(core::error_code::IO_FAILURE, "the staged program changed during the icon update");
        }
        if (MoveFileExW(candidate.c_str(), original.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return core::status::success();
        }
        CONJURE_TRY(wait.retry("couldn't replace the staged player", GetLastError()));
    }
}
