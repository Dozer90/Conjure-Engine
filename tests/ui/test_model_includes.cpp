#include "conjure/testing/doctest.h"

#include "conjure/core/types.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// The UI document model (engine/src/ui/model) includes only the standard library, core, yyjson, its own headers and
// UI headers that themselves include only those, so it can move into a library of its own (docs/design/19_ui_system.md
// 3.1). The check follows every UI header it reaches.

using namespace conjure;

namespace {

    namespace fs = std::filesystem;

    struct model_include {
        std::string name = {};
        bool quoted = false;
    };

    [[nodiscard]] std::vector<model_include> includes_of(const fs::path &file) {
        std::ifstream stream(file);
        REQUIRE_MESSAGE(stream.good(), "cannot read " << file.string());
        std::vector<model_include> includes = {};
        std::string line = {};
        while (std::getline(stream, line)) {
            const usize hash = line.find_first_not_of(" \t");
            if (hash == std::string::npos || line.compare(hash, 8, "#include") != 0) {
                continue;
            }
            const usize open = line.find_first_of("\"<", hash + 8);
            if (open == std::string::npos) {
                continue;
            }
            const char close = line[open] == '"' ? '"' : '>';
            const usize end = line.find(close, open + 1);
            REQUIRE(end != std::string::npos);
            includes.push_back(model_include{line.substr(open + 1, end - open - 1), line[open] == '"'});
        }
        return includes;
    }

    // The problems of one file: each include outside the rule, with the UI headers it reaches checked in turn.
    void check_file(
      const fs::path &file,
      const fs::path &includeRoot,
      std::set<fs::path> &seen,
      std::vector<std::string> &bad
    ) {
        if (!seen.insert(fs::weakly_canonical(file)).second) {
            return;
        }
        for (const model_include &include : includes_of(file)) {
            const std::string_view name = include.name;
            if (!include.quoted) {
                if (name.find('/') != std::string_view::npos || name.find('.') != std::string_view::npos) {
                    if (name != "yyjson.h") {
                        bad.push_back(file.filename().string() + ": <" + include.name + ">");
                    }
                }
                continue;
            }
            if (name.starts_with("conjure/core/")) {
                continue;
            }
            if (name.starts_with("conjure/ui/")) {
                check_file(includeRoot / name, includeRoot, seen, bad);
                continue;
            }
            if (name.starts_with("conjure/")) {
                bad.push_back(file.filename().string() + ": \"" + include.name + "\"");
                continue;
            }
            const fs::path local = file.parent_path() / name;
            const bool sibling = fs::exists(local) &&
              fs::weakly_canonical(local).parent_path() == fs::weakly_canonical(file.parent_path());
            if (!sibling) {
                bad.push_back(file.filename().string() + ": \"" + include.name + "\"");
                continue;
            }
            check_file(local, includeRoot, seen, bad);
        }
    }
}

TEST_CASE("ui_model - includes stay inside core and yyjson") {
    const fs::path modelDir = CONJURE_UI_MODEL_DIR;
    const fs::path includeRoot = CONJURE_UI_INCLUDE_ROOT;
    REQUIRE(fs::is_directory(modelDir));
    std::set<fs::path> seen = {};
    std::vector<std::string> bad = {};
    usize files = 0;
    for (const fs::directory_entry &entry : fs::directory_iterator(modelDir)) {
        const fs::path &path = entry.path();
        if (path.extension() == ".h" || path.extension() == ".cpp") {
            check_file(path, includeRoot, seen, bad);
            ++files;
        }
    }
    CHECK(files >= 8);
    std::sort(bad.begin(), bad.end());
    for (const std::string &problem : bad) {
        FAIL_CHECK(problem);
    }
}
