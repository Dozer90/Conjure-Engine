#include "conjure/testing/doctest.h"

#include "conjure/core/types.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

// FreeType stays inside the conjure_freetype component (docs/design/19_ui_system.md 12.1.15): no source of
// conjure_text outside engine/src/text/freetype/, and no public text header, includes ft2build.h or a freetype/
// header, so the engine reaches FreeType only through the component's C boundary.

using namespace conjure;

namespace {

    namespace fs = std::filesystem;

    // The target of an #include line ("" for any other line), without its quotes or angle brackets. Blanks may stand
    // before and after the '#'.
    [[nodiscard]] std::string include_target(const std::string &line) {
        const usize hash = line.find_first_not_of(" \t");
        if (hash == std::string::npos || line[hash] != '#') {
            return {};
        }
        const usize directive = line.find_first_not_of(" \t", hash + 1);
        if (directive == std::string::npos || line.compare(directive, 7, "include") != 0) {
            return {};
        }
        const usize open = line.find_first_of("\"<", directive + 7);
        if (open == std::string::npos) {
            return {};
        }
        const char close = line[open] == '"' ? '"' : '>';
        const usize end = line.find(close, open + 1);
        if (end == std::string::npos) {
            return {};
        }
        return line.substr(open + 1, end - open - 1);
    }

    [[nodiscard]] bool is_freetype_include(std::string_view target) noexcept {
        return target == "ft2build.h" || target.starts_with("freetype/");
    }

    // Every FreeType include of the C++ files under 'directory', skipping the component's own folder.
    void collect(const fs::path &directory, const fs::path &component, std::vector<std::string> &found, usize &files) {
        for (const fs::directory_entry &entry : fs::recursive_directory_iterator(directory)) {
            const fs::path &path = entry.path();
            if (path.extension() != ".h" && path.extension() != ".cpp") {
                continue;
            }
            const fs::path relative = fs::relative(path, component);
            if (!relative.empty() && !relative.native().starts_with(fs::path("..").native())) {
                continue;
            }
            ++files;
            std::ifstream stream(path);
            REQUIRE_MESSAGE(stream.good(), "cannot read " << path.string());
            std::string line = {};
            while (std::getline(stream, line)) {
                const std::string target = include_target(line);
                if (is_freetype_include(target)) {
                    found.push_back(path.filename().string() + ": " + target);
                }
            }
        }
    }
}

TEST_CASE("text_freetype - includes stay inside freetype/") {
    const fs::path sources = CONJURE_TEST_TEXT_SOURCE_DIRECTORY;
    const fs::path headers = CONJURE_TEST_TEXT_INCLUDE_DIRECTORY;
    const fs::path component = sources / "freetype";
    REQUIRE(fs::is_directory(sources));
    REQUIRE(fs::is_directory(headers));
    REQUIRE(fs::is_directory(component));

    std::vector<std::string> found = {};
    usize files = 0;
    collect(sources, component, found, files);
    collect(headers, component, found, files);
    CHECK(files >= 20);
    for (const std::string &include : found) {
        FAIL_CHECK(include);
    }

    // The component's own sources do include FreeType, so the scan reads the includes it is meant to find.
    std::vector<std::string> inside = {};
    usize componentFiles = 0;
    collect(component, sources / "missing", inside, componentFiles);
    CHECK(componentFiles >= 4);
    CHECK_FALSE(inside.empty());
}
