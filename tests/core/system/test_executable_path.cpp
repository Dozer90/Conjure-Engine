#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "conjure/core/executable_path.h"
#include "conjure/core/platform_detect.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#endif

// executable_path.h: the directory of the running executable, which the engine resolves engine://, the shader index
// and the engine plugins against, and conjure_runtime the project.json of an exported game.

using namespace conjure;
using namespace conjure::testing;

TEST_SUITE("core/executable_path") {

    TEST_CASE("executable_directory - names the running executable's directory whatever the current directory") {
        temp_directory directory("core_executable_path");
        std::error_code error = {};
        const std::filesystem::path previous = std::filesystem::current_path(error);
        REQUIRE_FALSE(error);
        std::filesystem::current_path(directory.path(), error);
        REQUIRE_FALSE(error);
        const std::filesystem::path found = core::executable_directory();
        std::filesystem::current_path(previous, error);
        REQUIRE_FALSE(error);

        CHECK(found.is_absolute());
        CHECK_FALSE(std::filesystem::equivalent(found, directory.path(), error));

        // The test executable itself lives there (conjure_core_system_tests, with the platform's suffix).
        bool holdsTests = false;
        std::filesystem::directory_iterator walker(found, error);
        const std::filesystem::directory_iterator end = {};
        while (!error && walker != end) {
            std::error_code status = {};
            const bool regular = walker->is_regular_file(status);
            if (regular && walker->path().stem().string().starts_with("conjure_core_system_tests")) {
                holdsTests = true;
            }
            walker.increment(error);
        }
        CHECK_FALSE(error);
        CHECK(holdsTests);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("regression - code sweep F466 executable_directory names the directory of a program in a folder deeper "
      "than MAX_PATH") {
        // The runtime had its own copy of the function, with a buffer of MAX_PATH characters: from such a folder it
        // took the current directory for the game's and said nothing. Windows starts a program there only by its
        // extended-length path given as the application name, which core::process does not do.
        temp_directory directory("core_executable_deep");
        std::filesystem::path deep = directory.path();
        while (deep.native().size() < 2 * MAX_PATH) {
            deep /= std::wstring(60, L'd');
        }
        deep = extended_length_path(deep);
        std::error_code error = {};
        std::filesystem::create_directories(deep, error);
        REQUIRE_FALSE(error);
        const std::filesystem::path program = deep / "deep_child.exe";
        std::filesystem::copy_file(CONJURE_PROCESS_CHILD_PATH, program, error);
        REQUIRE_FALSE(error);
        const std::filesystem::path answer = directory.path() / "answer.txt";

        std::wstring commandLine = L"deep_child executable-directory \"" + answer.wstring() + L"\"";
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child = {};
        const BOOL started = CreateProcessW(
          program.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
          &child
        );
        REQUIRE_MESSAGE(started != FALSE, "CreateProcessW failed: " << GetLastError());
        const DWORD waited = WaitForSingleObject(child.hProcess, 60000);
        DWORD exitCode = 1;
        GetExitCodeProcess(child.hProcess, &exitCode);
        if (waited != WAIT_OBJECT_0) {
            TerminateProcess(child.hProcess, 1);
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        REQUIRE(waited == WAIT_OBJECT_0);
        REQUIRE(exitCode == 0);

        std::ifstream stream(answer, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        CHECK(std::filesystem::path(std::u8string(text.begin(), text.end())) == deep);
    }
#endif
}
