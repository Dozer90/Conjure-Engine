// Helper program the export tests name as a tool of the export pipeline (export_settings::cmakeExecutable), so that
// a case proves which command line a step ran without a real CMake (code sweep F081). It has no engine dependency.
//
// Each run appends its arguments, joined by single spaces, as one line to export_stub_calls.txt in its working
// directory, which the pipeline sets to the project root. When export_stub_mode.txt exists there, the program does
// what its lines say, in their order, and then exits 0:
//
//   exit <code>            print "stub failed" to stdout and exit with <code>
//   print <file>           copy the bytes of <file> to stdout, as the output of a real CMake
//   write <path> <text>    write the rest of the line to <path>, whose folders are made when they are missing, as a
//                          build writes its binary
//   when <part> <line>     do as <line> says only when the arguments hold <part>, a word without spaces: the
//                          commands of two build folders differ
//
// Paths are relative to the working directory and hold no spaces. A line that says anything else ends the program,
// with 0. A file that it cannot read or write ends it with 97, a code no case asks for, so the case fails on that code
// and not on a line that is missing. A tool that outlives the pipeline's process timeout is the "sleep" mode of
// conjure_process_child, and one that runs until a case lets it end is its "wait-for" mode: the export tests run both
// through a replaying copy (tests/core/system/process_child.cpp).

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {

    constexpr std::string_view CALLS_FILE_NAME = "export_stub_calls.txt";
    constexpr std::string_view MODE_FILE_NAME = "export_stub_mode.txt";
    constexpr std::string_view EXIT_MODE = "exit ";
    constexpr std::string_view PRINT_MODE = "print ";
    constexpr std::string_view WRITE_MODE = "write ";
    constexpr std::string_view WHEN_MODE = "when ";
    constexpr int FILE_NOT_USABLE = 97;

    /// <summary>
    /// Cuts the first word off 'text', with the space behind it, and returns it.
    /// </summary>
    std::string_view take_word(std::string_view &text) {
        const std::size_t space = text.find(' ');
        const std::string_view word = text.substr(0, space);
        text.remove_prefix(space == std::string_view::npos ? text.size() : space + 1);
        return word;
    }

    bool print_file(std::string_view name) {
        std::ifstream file{std::string(name), std::ios::binary};
        if (!file.is_open()) {
            return false;
        }
        // Inserting an empty buffer sets the stream's failbit, so the bytes come through a string.
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::cout << bytes << std::flush;
        return true;
    }

    bool write_file(std::string_view name, std::string_view text) {
        const std::filesystem::path path(name);
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
        file.close();
        return static_cast<bool>(file);
    }

    /// <summary>
    /// Does as one line of the mode file says for the command line 'arguments'. Returns the code to exit with, or
    /// nothing when the next line is to follow.
    /// </summary>
    std::optional<int> follow(std::string_view line, std::string_view arguments) {
        while (line.starts_with(WHEN_MODE)) {
            line.remove_prefix(WHEN_MODE.size());
            if (arguments.find(take_word(line)) == std::string_view::npos) {
                return std::nullopt;
            }
        }
        if (line.starts_with(PRINT_MODE)) {
            return print_file(line.substr(PRINT_MODE.size())) ? std::nullopt : std::optional<int>(FILE_NOT_USABLE);
        }
        if (line.starts_with(WRITE_MODE)) {
            line.remove_prefix(WRITE_MODE.size());
            const std::string_view path = take_word(line);
            return write_file(path, line) ? std::nullopt : std::optional<int>(FILE_NOT_USABLE);
        }
        if (!line.starts_with(EXIT_MODE)) {
            return 0;
        }
        const std::string_view digits = line.substr(EXIT_MODE.size());
        int exitCode = 0;
        const std::from_chars_result parsed = std::from_chars(digits.data(), digits.data() + digits.size(), exitCode);
        if (parsed.ec != std::errc{}) {
            return 0;
        }
        std::cout << "stub failed" << std::endl;
        return exitCode;
    }
}

int main(int argc, char **argv) {
    std::string arguments = {};
    for (int index = 1; index < argc; ++index) {
        if (index > 1) {
            arguments += ' ';
        }
        arguments += argv[index];
    }
    {
        std::ofstream calls(std::string(CALLS_FILE_NAME), std::ios::binary | std::ios::app);
        calls << arguments << '\n';
        calls.close();
        if (!calls) {
            return FILE_NOT_USABLE;
        }
    }

    std::ifstream modeFile{std::string(MODE_FILE_NAME), std::ios::binary};
    std::string line = {};
    while (modeFile.is_open() && std::getline(modeFile, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        const std::optional<int> exitCode = follow(line, arguments);
        if (exitCode.has_value()) {
            return *exitCode;
        }
    }
    return 0;
}
