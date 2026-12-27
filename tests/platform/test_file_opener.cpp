#include "conjure/testing/doctest.h"
#include "conjure/testing/temp_directory.h"

#include "platform_test_support.h"

#include "conjure/platform/file_opener.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"
#include "platform/file_opener_internal.h"

#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#if CONJURE_PLATFORM_WINDOWS
    #include "conjure/core/com_scope.h"
    #include "platform/file_opener_windows.h"

    #include <objbase.h>
    #include <shlobj_core.h>
#endif

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

// file_opener.h (#422): a file handed to the desktop. What is refused before the desktop is asked, and the POSIX
// programs' arguments and message, are checked on every host. No case opens a program: a hands-on check covers that.

using namespace conjure;
using namespace conjure::platform;
using namespace conjure::platform::detail;

namespace {
    [[nodiscard]] std::string utf8_of(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }
}

TEST_SUITE("platform/file_opener") {

    TEST_CASE("file_opener - a relative path, a missing file and a folder are refused by name") {
        const std::unique_ptr<window> owner = test_support::create_null_window();
        const testing::temp_directory scratch("file_opener");
        const core::result<void> relative = open_with_default_program(*owner, "scripts/Swing.cs");
        REQUIRE_FALSE(relative.has_value());
        CHECK(relative.get_error().is(core::error_code::INVALID_ARGUMENT));
        const std::string missing = utf8_of(scratch.path() / "Swing.cs");
        const core::result<void> gone = open_with_default_program(*owner, missing);
        REQUIRE_FALSE(gone.has_value());
        CHECK(gone.get_error().is(core::error_code::NOT_FOUND));
        CHECK(gone.get_error().message().find(missing) != std::string::npos);
        const core::result<void> folder = show_in_file_manager(*owner, utf8_of(scratch.path()));
        REQUIRE_FALSE(folder.has_value());
        CHECK(folder.get_error().is(core::error_code::NOT_FOUND));
    }

    TEST_CASE("file_opener - #495 Open in Explorer accepts only absolute existing folders before the desktop") {
        const auto owner = test_support::create_null_window();
        const testing::temp_directory scratch("open_folder");
        const auto file = scratch.write_file("Notes.txt", "text");
        CONJURE_CHECK_ERROR(open_folder(*owner, "assets"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(open_folder(*owner, utf8_of(file)), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(open_folder(*owner, utf8_of(scratch.path() / "Gone")), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(open_folder(*owner, utf8_of(scratch.path())), platform_error::FEATURE_UNAVAILABLE);
    }

    TEST_CASE("file_opener - #495 a folder beside a program uses the folder itself") {
        const testing::temp_directory scratch("folder_identity");
        const auto folder = scratch.path() / "tools";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(folder, error));
        const auto executable = scratch.write_file("tools.exe", "unused");
        const auto batch = scratch.write_file("tools.bat", "unused");
        const std::string path = utf8_of(folder);
        const auto owner = test_support::create_null_window();
        CONJURE_CHECK_ERROR(open_folder(*owner, path), platform_error::FEATURE_UNAVAILABLE);
        CONJURE_CHECK_ERROR(open_folder(*owner, utf8_of(executable)), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(open_folder(*owner, utf8_of(batch)), core::error_code::NOT_FOUND);
        CHECK(opener_command(true, path, open_action::OPEN_FOLDER).arguments == std::vector<std::string>{path});
        CHECK(opener_command(false, path, open_action::OPEN_FOLDER).arguments == std::vector<std::string>{path});
#if CONJURE_PLATFORM_WINDOWS
        const core::com_scope com;
        APTTYPE apartment = APTTYPE_CURRENT;
        APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
        REQUIRE(CoGetApartmentType(&apartment, &qualifier) == S_OK);
        SHELLEXECUTEINFOW info = {};
        // hand_to_system gives the Windows shell native separators, even for a path supplied with '/'.
        const std::wstring shellFolder = std::filesystem::path(folder).make_preferred().wstring();
        const std::wstring shellFile = std::filesystem::path(executable).make_preferred().wstring();
        REQUIRE(prepare_folder_open(nullptr, shellFolder.c_str(), info) == ERROR_SUCCESS);
        CHECK(info.lpFile == nullptr);
        CHECK((info.fMask & SEE_MASK_IDLIST) != 0);
        REQUIRE(info.lpIDList != nullptr);
        wchar_t parsed[MAX_PATH] = {};
        const bool resolved = SHGetPathFromIDListW(static_cast<PCIDLIST_ABSOLUTE>(info.lpIDList), parsed) != FALSE;
        CoTaskMemFree(info.lpIDList);
        REQUIRE(resolved);
        CHECK(std::filesystem::equivalent(folder, parsed, error));
        CHECK(prepare_folder_open(nullptr, shellFile.c_str(), info) != ERROR_SUCCESS);
#endif
    }

    TEST_CASE("file_opener - a window of the null backend opens nothing and says so") {
        const std::unique_ptr<window> owner = test_support::create_null_window();
        const testing::temp_directory scratch("file_opener");
        const std::filesystem::path file = scratch.path() / "Swing.cs";
        std::ofstream(file) << "class Swing {}\n";
        const core::result<void> opened = open_with_default_program(*owner, utf8_of(file));
        REQUIRE_FALSE(opened.has_value());
        CHECK(opened.get_error().is(platform_error::FEATURE_UNAVAILABLE));
        const core::result<void> shown = show_in_file_manager(*owner, utf8_of(file));
        REQUIRE_FALSE(shown.has_value());
        CHECK(shown.get_error().is(platform_error::FEATURE_UNAVAILABLE));
    }

    TEST_CASE("opener_command - each desktop's program gets the path as one argument") {
        const std::string file = "/home/my games/scripts/Swing.cs";
        const core::process_detached_desc linuxOpen = opener_command(false, file, open_action::OPEN);
        CHECK(linuxOpen.executable == "xdg-open");
        CHECK(linuxOpen.arguments == std::vector<std::string>{file});
        // xdg-open would open the file itself: the folder is all it can show.
        CHECK(opener_command(false, file, open_action::SHOW_IN_FOLDER).arguments ==
          std::vector<std::string>{"/home/my games/scripts"});
        const core::process_detached_desc macOpen = opener_command(true, file, open_action::OPEN);
        CHECK(macOpen.executable == "open");
        CHECK(macOpen.arguments == std::vector<std::string>{file});
        CHECK(opener_command(true, file, open_action::SHOW_IN_FOLDER).arguments ==
          std::vector<std::string>{"-R", file});
    }

    TEST_CASE("asks_for_program - without a program for the file, or with one that is gone, the person chooses") {
        CHECK(asks_for_program(WIN32_NO_ASSOCIATION));
        CHECK(asks_for_program(WIN32_FILE_NOT_FOUND));
        CHECK(asks_for_program(WIN32_PATH_NOT_FOUND));
        // It went well, access is denied, the person closed the choice.
        for (const u32 other : {0u, 5u, 1223u}) {
            CAPTURE(other);
            CHECK_FALSE(asks_for_program(other));
        }
    }

    TEST_CASE("error_of_hresult - a Win32 error comes out of its HRESULT, any other failure stays whole") {
        CHECK(error_of_hresult(0x80070002u) == 2);
        CHECK(error_of_hresult(0x80070005u) == 5);
        // E_FAIL, and an error of another facility with the same low bits.
        CHECK(error_of_hresult(0x80004005u) == 0x80004005u);
        CHECK(error_of_hresult(0x80040002u) == 0x80040002u);
    }

    TEST_CASE("missing_opener_message - names the kind of file and the program that is not installed") {
        CHECK(missing_opener_message("xdg-open", "/game/scripts/Swing.cs", open_action::OPEN) ==
          "No program could be started for .cs files (xdg-open wasn't found).");
        CHECK(missing_opener_message("xdg-open", "/game/LICENSE", open_action::OPEN) ==
          "No program could be started for these files (xdg-open wasn't found).");
        CHECK(missing_opener_message("xdg-open", "/game/scripts/Swing.cs", open_action::SHOW_IN_FOLDER) ==
          "The file manager could not be started (xdg-open wasn't found).");
    }
}
