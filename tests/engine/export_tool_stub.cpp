// Helper program the export tests name as a tool of the export pipeline (export_settings::cmakeExecutable), so that
// a case proves which command line a step ran without a real CMake (code sweep F081). It has no engine dependency.
//
// Each run appends its arguments, joined by single spaces, as one line to export_stub_calls.txt in its working
// directory, which the pipeline sets to the project root. When export_stub_mode.txt exists there and its first line
// reads 'exit <code>', the program prints "stub failed" to stdout and exits with <code>; otherwise it exits 0. A
// calls file it cannot write exits 97, a code no case asks for, so a case that expected a call sees that failure
// instead of a missing line. A tool that outlives the pipeline's process timeout is the "sleep" mode of
// conjure_process_child, which the export tests run through a replaying copy (tests/core/system/process_child.cpp).

#include <charconv>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

    constexpr std::string_view CALLS_FILE_NAME = "export_stub_calls.txt";
    constexpr std::string_view MODE_FILE_NAME = "export_stub_mode.txt";
    constexpr std::string_view EXIT_MODE = "exit ";
    constexpr int CALLS_NOT_WRITTEN = 97;
}

int main(int argc, char **argv) {
    std::string line = {};
    for (int index = 1; index < argc; ++index) {
        if (index > 1) {
            line += ' ';
        }
        line += argv[index];
    }
    {
        std::ofstream calls(std::string(CALLS_FILE_NAME), std::ios::binary | std::ios::app);
        calls << line << '\n';
        calls.close();
        if (!calls) {
            return CALLS_NOT_WRITTEN;
        }
    }

    std::ifstream modeFile{std::string(MODE_FILE_NAME), std::ios::binary};
    std::string mode = {};
    if (!modeFile.is_open() || !std::getline(modeFile, mode)) {
        return 0;
    }
    while (!mode.empty() && (mode.back() == '\r' || mode.back() == ' ')) {
        mode.pop_back();
    }
    if (!mode.starts_with(EXIT_MODE)) {
        return 0;
    }
    const std::string_view digits = std::string_view(mode).substr(EXIT_MODE.size());
    int exitCode = 0;
    const std::from_chars_result parsed = std::from_chars(digits.data(), digits.data() + digits.size(), exitCode);
    if (parsed.ec != std::errc{}) {
        return 0;
    }
    std::cout << "stub failed" << std::endl;
    return exitCode;
}
