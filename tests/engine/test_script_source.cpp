#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "conjure/core/hash.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/engine/script_source.h"

#include <string_view>

using namespace conjure;
using namespace conjure::engine;

TEST_SUITE("engine/script_source") {

    TEST_CASE("read_project_source - an unreadable or replaced file cannot prove that a class is gone") {
        const testing::temp_directory directory = {};
        constexpr std::string_view SOURCE = "class Swing {}";
        const project_script script = {.file = directory.path() / "Swing.cs", .hash = core::hash::fnv1a64(SOURCE)};
        CHECK_FALSE(csharp::read_project_source(script).isComplete);
        CONJURE_REQUIRE_OK(directory.write_text("Swing.cs", SOURCE));
        CHECK(csharp::read_project_source(script).isComplete);
        CONJURE_REQUIRE_OK(directory.write_text("Swing.cs", "class Door {}"));
        const csharp::source_file replaced = csharp::read_project_source(script);
        CHECK_FALSE(replaced.isComplete);
        REQUIRE(replaced.classes.size() == 1);
        CHECK(replaced.classes.front().fullName == "Door");
    }

    TEST_CASE("read_source - unfinished text cannot establish that a class is missing") {
        for (const std::string_view text : {
               "/* class Swing {}", "class Swing {", "}", "class Swing", "#if DEBUG\nclass Swing {}",
               "class A {} \"open", "class A {} @\"open\n", "class A {} \"\"\"open", "'x", "class \\u0053wing {}"
             }) {
            CAPTURE(text);
            CHECK_FALSE(csharp::read_source(text).isComplete);
        }
        const csharp::source_file file = csharp::read_source(
          "/* closed */ namespace Game; class Swing { string Name = \"}\"; char Letter = '{'; }"
        );
        CHECK(file.isComplete);
        REQUIRE(file.classes.size() == 1);
        CHECK(file.classes.front().fullName == "Game.Swing");
        CHECK(csharp::read_source("").isComplete);
    }

    TEST_CASE("read_source - conditional namespaces and types can hide the name after the directive") {
        for (const std::string_view text : {
               "#if DEMO\nnamespace Demo;\n#else\nnamespace Game;\n#endif\nclass Swing {}",
               "#if DEMO\nnamespace Demo;\n#endif\nclass Swing {}",
               "#if A\nnamespace Game;\n#elif B\nnamespace Demo;\n#else\nnamespace Game;\n#endif\nclass Swing {}",
               "#if A\nnamespace First {\n#else\nnamespace Other {\n#endif\nclass Swing {} }",
               "#if A\nnamespace First\n#else\nnamespace Other\n#endif\n{ class Swing {} }",
               "#if FAST\nclass Fast {\n#else\nclass Slow {\n#endif\nclass Inner {} }",
               "#if FAST\nclass Fast\n#else\nclass Slow\n#endif\n{ class Inner {} }"
             }) {
            CAPTURE(text);
            CHECK_FALSE(csharp::read_source(text).isComplete);
        }
        CHECK(csharp::read_source(
          "#if A\nnamespace Game;\n#else\nnamespace Game;\n#endif\nclass Swing {}"
        ).isComplete);
        CHECK(csharp::read_source(
          "class Door { void Open() {\n#if A\n{\n#endif\nOpen();\n#if A\n}\n#endif\n} }"
        ).isComplete);
    }

    TEST_CASE("script_section_status - only a reliable absence allows Locate and Remove") {
        using state = script_section_state;
        CHECK(script_section_status({}) == state::NOT_COMPILED);
        CHECK(script_section_status({.mayBeMissing = true}) == state::MISSING);
        CHECK(script_section_status({.mayBeMissing = true, .hasRuntime = false}) == state::MISSING);
        CHECK(script_section_status({.mayBeMissing = true, .isLoaded = true}) == state::MISSING);
        CHECK(script_section_status({.isDeclared = true, .mayBeMissing = true}) == state::NOT_COMPILED);
        CHECK(script_section_status({.mayBeMissing = true, .isCompiling = true}) == state::COMPILING);
        CHECK(script_section_status({.mayBeMissing = true, .hasFileError = true}) == state::FILE_ERROR);
        CHECK(script_section_status({.mayBeMissing = true, .hasBuildError = true}) == state::BUILD_ERROR);
    }

    TEST_CASE("script_section_status - a known class is distinct from a loaded one") {
        using state = script_section_state;
        CHECK(script_section_status({.hasRuntime = false, .isCompiling = true}) == state::NO_RUNTIME);
        CHECK(script_section_status({.hasFileError = true, .isLoaded = true}) == state::FILE_ERROR);
        CHECK(script_section_status({.isLeftOut = true, .isLoaded = true}) == state::LEFT_OUT);
        CHECK(script_section_status({.isDeclared = true, .isCompiled = true}) == state::UNUSABLE);
        CHECK(script_section_status({.isCompiled = true}) == state::NOT_COMPILED);
        CHECK(script_section_status({.isDeclared = true, .isCompiled = true, .isUsable = true}) ==
          state::NOT_COMPILED);
        CHECK(script_section_status({.isChanged = true, .isLoaded = true, .isNotRunning = true}) == state::CHANGED);
        CHECK(script_section_status({.isLoaded = true, .isNotRunning = true}) == state::NOT_RUNNING);
        CHECK(script_section_status({.hasBuildError = true, .isLoaded = true}) == state::LOADED);
    }
}
