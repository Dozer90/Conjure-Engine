#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "engine/game_icon.h"

#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/image.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {
    class player_hold {
        private:
            HANDLE mHandle = INVALID_HANDLE_VALUE;

        public:
            player_hold() = default;
            player_hold(const player_hold &) = delete;
            player_hold &operator=(const player_hold &) = delete;

            ~player_hold() {
                release();
            }

            void take(const std::filesystem::path &path, DWORD sharing) {
                release();
                mHandle = CreateFileW(path.c_str(), GENERIC_READ, sharing, nullptr, OPEN_EXISTING, 0, nullptr);
                REQUIRE(mHandle != INVALID_HANDLE_VALUE);
            }

            void release() {
                if (mHandle != INVALID_HANDLE_VALUE) {
                    CloseHandle(mHandle);
                    mHandle = INVALID_HANDLE_VALUE;
                }
            }
    };

    struct player_copy {
        temp_directory directory{"icon_resources"};
        std::filesystem::path program = directory.file("new/Game.exe");
        std::vector<core::image> images = {};

        player_copy() {
            REQUIRE(std::filesystem::create_directories(program.parent_path()));
            REQUIRE(std::filesystem::copy_file(CONJURE_EXPORT_TOOL_STUB_PATH, program));
            for (const u32 side : game_icon::SIZES) {
                core::image &icon = images.emplace_back(side, side);
                icon.fill({17, 2, 66, 255});
                icon.set_pixel(0, side - 1, {1, 2, 3, 4});
            }
        }

        [[nodiscard]] std::vector<std::byte> bytes() const {
            core::vfs::native_file_system files(directory.path(), true);
            const auto result = files.read_file("new/Game.exe");
            CONJURE_REQUIRE_OK(result);
            return *result;
        }
    };

    [[nodiscard]] std::span<const std::byte> resource_bytes(HMODULE module, WORD kind, LPCWSTR name) {
        const auto found = FindResourceW(module, name, MAKEINTRESOURCEW(kind));
        REQUIRE(found != nullptr);
        const auto handle = LoadResource(module, found);
        REQUIRE(handle != nullptr);
        const auto *data = static_cast<const std::byte *>(LockResource(handle));
        REQUIRE(data != nullptr);
        return {data, SizeofResource(module, found)};
    }

    // Change one field in the real, freshly committed resources. The test tool has one named group.
    // Keep the surrounding bytes valid so a failure cannot come from a truncated executable.
    struct icon_fixture {
        std::span<std::byte> bytes = {};

        template <typename T>
        [[nodiscard]] T read(usize at) const {
            REQUIRE(at <= bytes.size());
            REQUIRE(sizeof(T) <= bytes.size() - at);
            T result = {};
            std::memcpy(&result, bytes.data() + at, sizeof(T));
            return result;
        }

        void put(usize at, DWORD value) const {
            REQUIRE(at <= bytes.size());
            REQUIRE(sizeof(value) <= bytes.size() - at);
            std::memcpy(bytes.data() + at, &value, sizeof(value));
        }

        [[nodiscard]] usize entry(usize table, DWORD id) const {
            const auto directory = read<IMAGE_RESOURCE_DIRECTORY>(table);
            const usize names = directory.NumberOfNamedEntries * sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY);
            usize at = table + sizeof(directory) + names;
            for (WORD i = 0; i < directory.NumberOfIdEntries; ++i) {
                if (read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(at).Name == id) {
                    return at;
                }
                at += sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY);
            }
            FAIL("missing entry in the unmodified icon fixture");
            return 0;
        }

        [[nodiscard]] usize file_offset(DWORD rva) const {
            const auto dos = read<IMAGE_DOS_HEADER>(0);
            const auto pe = static_cast<usize>(dos.e_lfanew);
            const auto nt = read<IMAGE_NT_HEADERS64>(pe);
            for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
                const auto section = read<IMAGE_SECTION_HEADER>(pe + sizeof(nt) + i * sizeof(IMAGE_SECTION_HEADER));
                if (rva >= section.VirtualAddress && rva - section.VirtualAddress < section.SizeOfRawData) {
                    return static_cast<usize>(section.PointerToRawData) + (rva - section.VirtualAddress);
                }
            }
            FAIL("missing section in the unmodified icon fixture");
            return 0;
        }
    };

    enum class icon_damage : u8 { DIRECTORY, GROUP_NAME, FRAME_ID, DATA_ENTRY, FRAME_ADDRESS, LAST_BYTE };

    void damage_copy(icon_fixture file, icon_damage damage) {
        const auto dos = file.read<IMAGE_DOS_HEADER>(0);
        const auto nt = file.read<IMAGE_NT_HEADERS64>(static_cast<usize>(dos.e_lfanew));
        const auto &resources = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
        const auto root = file.file_offset(resources.VirtualAddress);
        REQUIRE(file.bytes.size() < 0x7ffffffcu);
        const auto group = file.entry(root, 14);
        if (damage == icon_damage::DIRECTORY) {
            file.put(group + sizeof(DWORD), 0xfffffffcu);  // high bit selects a subdirectory
            return;
        }
        if (damage == icon_damage::GROUP_NAME) {
            const auto names = root + file.read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(group).OffsetToDirectory;
            REQUIRE(file.read<IMAGE_RESOURCE_DIRECTORY>(names).NumberOfNamedEntries == 1);
            const auto named = file.read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(names + sizeof(IMAGE_RESOURCE_DIRECTORY));
            const auto first = root + named.NameOffset + sizeof(WORD);
            REQUIRE(file.read<wchar_t>(first) == L'G');
            file.bytes[first] = std::byte{'X'};
            return;
        }
        const auto type = file.read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(file.entry(root, 3));
        const auto last = file.entry(root + type.OffsetToDirectory, 8);
        if (damage == icon_damage::FRAME_ID) {
            file.put(last, 9);
            return;
        }
        const auto languages = root + file.read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(last).OffsetToDirectory;
        const auto neutral = file.entry(languages, 0);
        if (damage == icon_damage::DATA_ENTRY) {
            file.put(neutral + sizeof(DWORD), 0x7ffffffcu);
            return;
        }
        const auto data = root + file.read<IMAGE_RESOURCE_DIRECTORY_ENTRY>(neutral).OffsetToData;
        if (damage == icon_damage::FRAME_ADDRESS) {
            file.put(data, 0xfffffffcu);
            return;
        }
        const auto frame = file.read<IMAGE_RESOURCE_DATA_ENTRY>(data);
        REQUIRE(frame.Size > 0);
        const auto changed = file.file_offset(frame.OffsetToData) + frame.Size - 1;
        REQUIRE(changed < file.bytes.size());
        file.bytes[changed] ^= std::byte{1};
    }

    void check_rejected_copy(icon_damage damage) {
        const player_copy player = {};
        const auto original = player.bytes();
        core::manual_clock clock = {};
        bool changed = false;
        const auto proceed = [&] {
            std::error_code error = {};
            const auto size = std::filesystem::file_size(player.directory.file("icon-player.exe"), error);
            if (!error && !changed && size != original.size()) {
                core::vfs::native_file_system files(player.directory.path());
                auto copy = files.read_file("icon-player.exe");
                CONJURE_REQUIRE_OK(copy);
                damage_copy({*copy}, damage);
                CONJURE_REQUIRE_OK(files.write_file("icon-player.exe", *copy));
                changed = true;
            }
            return true;
        };
        const auto result = game_icon::embed(player.program, player.images, proceed, clock);
        REQUIRE(changed);
        REQUIRE_FALSE(result.has_value());
        CONJURE_CHECK_ERROR(result, core::error_code::IO_FAILURE);
        const std::error_code invalid(ERROR_INVALID_DATA, std::system_category());
        CHECK(result.get_error().message() ==
          "couldn't verify the new icon resources (" + core::system_error_message(invalid) + ")");
        CHECK(clock.now_seconds() == 0.0);
        CHECK(player.bytes() == original);
    }
}

TEST_SUITE("engine/game_icon_windows") {
    TEST_CASE("game_icon - the staged group has bottom-up BGRA bitmaps and the window's full PNG") {
        const player_copy player = {};
        CONJURE_REQUIRE_OK(game_icon::embed(player.program, player.images, [] { return true; }));
        const auto unload = [](HMODULE module) { FreeLibrary(module); };
        const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(unload)> library(
          LoadLibraryExW(player.program.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE), unload
        );
        REQUIRE(library != nullptr);
        const auto group = resource_bytes(library.get(), 14, L"GLFW_ICON");
        REQUIRE(group.size() == 6 + 14 * 8);
        CHECK(group[2] == std::byte{1});
        CHECK(group[4] == std::byte{8});
        for (usize i = 0; i < 8; ++i) {
            const usize offset = 6 + 14 * i;
            const u32 side = i == 7 ? 256u : game_icon::SIZES[i];
            CAPTURE(side);
            CHECK(static_cast<u8>(group[offset]) == (side & 255u));
            CHECK(group[offset + 1] == group[offset]);
            CHECK(group[offset + 6] == std::byte{32});
            const WORD id = static_cast<WORD>(static_cast<u8>(group[offset + 12]) +
              256u * static_cast<u8>(group[offset + 13]));
            const auto bytes = resource_bytes(library.get(), 3, MAKEINTRESOURCEW(id));
            if (side == 256) {
                const auto image = core::image::load_png(bytes);
                CONJURE_REQUIRE_OK(image);
                CHECK(std::ranges::equal(image->pixels(), player.images.back().pixels()));
            } else {
                REQUIRE(bytes.size() == 40 + 4 * side * side + 4 * ((side + 31) / 32) * side);
                CHECK(bytes[0] == std::byte{40});
                CHECK(static_cast<u8>(bytes[4]) == side);
                CHECK(static_cast<u8>(bytes[8]) == side * 2);
                CHECK(bytes[40] == std::byte{3});
                CHECK(bytes[41] == std::byte{2});
                CHECK(bytes[42] == std::byte{1});
                CHECK(bytes[43] == std::byte{4});
            }
        }
    }

    TEST_CASE("game_icon - a scanner releasing the player after four waits still leaves its icon in place") {
        const player_copy player = {};
        const auto original = player.bytes();
        player_hold hold = {};
        core::manual_clock clock = {};
        bool holdReadback = false;
        SUBCASE("copying") {
            hold.take(player.program, 0);
        }
        SUBCASE("reading back the updated copy") {
            holdReadback = true;
        }
        SUBCASE("replacing") {
            hold.take(player.program, FILE_SHARE_READ);
        }
        std::vector<f64> wakes = {};
        const auto proceed = [&] {
            const f64 now = clock.now_seconds();
            if (holdReadback) {
                const auto candidate = player.directory.file("icon-player.exe");
                std::error_code error = {};
                const auto size = std::filesystem::file_size(candidate, error);
                if (!error && size != original.size()) {
                    hold.take(candidate, 0);
                    holdReadback = false;
                }
            }
            if (now > 0.0 && (wakes.empty() || wakes.back() != now)) {
                wakes.push_back(now);
            }
            if (now >= 0.199) {
                hold.release();
            }
            return true;
        };
        CONJURE_REQUIRE_OK(game_icon::embed(player.program, player.images, proceed, clock));
        REQUIRE(wakes.size() == 4);
        for (usize i = 0; i < wakes.size(); ++i) {
            CHECK(wakes[i] == doctest::Approx(0.05 * static_cast<f64>(i + 1)));
        }
        CHECK(player.bytes() != original);
        const auto unload = [](HMODULE module) { FreeLibrary(module); };
        const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(unload)> library(
          LoadLibraryExW(player.program.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE), unload
        );
        REQUIRE(library != nullptr);
        const auto group = resource_bytes(library.get(), 14, L"GLFW_ICON");
        REQUIRE(group.size() == 6 + 14 * 8);
        CHECK(group[4] == std::byte{8});
    }

    TEST_CASE("game_icon - copy and replacement share two seconds before the warning and keep the player") {
        const player_copy player = {};
        const auto original = player.bytes();
        const auto game = engine_test::write_project(player.directory.file("project"), "Game");
        export_report report = {};
        report.runtimeFile = "Game.exe";
        core::manual_clock clock = {};
        player_hold hold = {};
        hold.take(player.program, 0);
        bool allowCopy = false;
        const auto proceed = [&] {
            if (!allowCopy && clock.now_seconds() >= 0.199) {
                hold.take(player.program, FILE_SHARE_READ);
                allowCopy = true;
            }
            return true;
        };
        game_icon::stage(game, player.program.parent_path(), report, proceed, clock);
        CHECK(allowCopy);
        CHECK(clock.now_seconds() == doctest::Approx(2.0));
        REQUIRE(report.warnings.size() == 1);
        CHECK(report.warnings.front().find("Game.exe': couldn't replace the staged player") != std::string::npos);
        hold.release();
        CHECK(player.bytes() == original);
    }

    TEST_CASE("game_icon - cancellation during a scanner hold never waits another interval") {
        const player_copy player = {};
        const auto original = player.bytes();
        core::manual_clock clock = {};
        player_hold hold = {};
        hold.take(player.program, 0);
        f64 stopAt = 0.0;
        SUBCASE("before the first wait") {
            stopAt = 0.0;
        }
        SUBCASE("during the hold") {
            stopAt = 0.05;
        }
        const auto proceed = [&] { return clock.now_seconds() < stopAt; };
        const auto stopped = game_icon::embed(player.program, player.images, proceed, clock);
        CONJURE_CHECK_ERROR(stopped, core::error_code::CANCELLED);
        CHECK(clock.now_seconds() == doctest::Approx(stopAt));
        hold.release();
        CHECK(player.bytes() == original);
    }

    TEST_CASE("game_icon - an occupied private name is not a scanner hold") {
        const player_copy player = {};
        const auto original = player.bytes();
        CONJURE_REQUIRE_OK(player.directory.write_text("icon-player.exe", "already here"));
        core::manual_clock clock = {};
        const auto failed = game_icon::embed(player.program, player.images, [] { return true; }, clock);
        REQUIRE_FALSE(failed.has_value());
        CHECK(clock.now_seconds() == 0.0);
        CHECK(std::filesystem::file_size(player.directory.file("icon-player.exe")) == 12);
        CHECK(player.bytes() == original);
    }

    TEST_CASE("game_icon - failing partway through an update or cancelling leaves all original bytes") {
        player_copy player = {};
        const auto original = player.bytes();
        REQUIRE_FALSE(original.empty());
        SUBCASE("the second image is invalid after the first update") {
            player.images[1] = core::image();
            const auto failed = game_icon::embed(player.program, player.images, [] { return true; });
            REQUIRE_FALSE(failed.has_value());
            CHECK(failed.get_error().message().find("20 px") != std::string::npos);
        }
        SUBCASE("cancel after Windows has committed the private icon") {
            bool stopped = false;
            const auto failed = game_icon::embed(player.program, player.images, [&] {
                const auto path = player.directory.file("icon-player.exe");
                std::error_code error = {};
                const auto size = std::filesystem::file_size(path, error);
                stopped = !error && size != original.size();
                return !stopped;
            });
            CHECK(stopped);
            CONJURE_CHECK_ERROR(failed, core::error_code::CANCELLED);
        }
        SUBCASE("the private copy loses its resources before verification") {
            bool replaced = false;
            const auto failed = game_icon::embed(player.program, player.images, [&] {
                const auto path = player.directory.file("icon-player.exe");
                std::error_code error = {};
                const auto size = std::filesystem::file_size(path, error);
                if (!error && !replaced && size != original.size()) {
                    CONJURE_REQUIRE_OK(player.directory.write_text("icon-player.exe", "damaged"));
                    replaced = true;
                }
                return true;
            });
            CHECK(replaced);
            REQUIRE_FALSE(failed.has_value());
            CHECK(failed.get_error().message().find("verify") != std::string::npos);
        }
        SUBCASE("the staged player is held against replacement") {
            const auto held = CreateFileW(
              player.program.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
              FILE_ATTRIBUTE_NORMAL, nullptr
            );
            REQUIRE(held != INVALID_HANDLE_VALUE);
            const auto failed = game_icon::embed(player.program, player.images, [] { return true; });
            CloseHandle(held);
            CHECK_FALSE(failed.has_value());
        }
        CHECK(player.bytes() == original);
    }

    TEST_CASE("game_icon - a data entry beyond the file fails verification without a retry") {
        SUBCASE("the language points past the file") {
            check_rejected_copy(icon_damage::DATA_ENTRY);
        }
        SUBCASE("the data points past the file") {
            check_rejected_copy(icon_damage::FRAME_ADDRESS);
        }
    }

    TEST_CASE("game_icon - a directory offset beyond the file fails verification without a retry") {
        check_rejected_copy(icon_damage::DIRECTORY);
    }

    TEST_CASE("game_icon - a missing named group fails verification without a retry") {
        check_rejected_copy(icon_damage::GROUP_NAME);
    }

    TEST_CASE("game_icon - a missing numbered frame fails verification without a retry") {
        check_rejected_copy(icon_damage::FRAME_ID);
    }

    TEST_CASE("game_icon - one changed byte in the last frame fails verification without a retry") {
        check_rejected_copy(icon_damage::LAST_BYTE);
    }
}
