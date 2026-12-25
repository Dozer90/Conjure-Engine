#include "conjure/testing/doctest.h"

#include "editor/core/script_source.h"

#include "conjure/core/string_utils.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The classes a C# source declares, read from its text, and which of a project's classes are scripts.

using namespace conjure;
using namespace conjure::editor;

namespace {
    using names = std::vector<std::string>;

    names class_names(const csharp::source_file &file) {
        names out = {};
        for (const csharp::class_declaration &declaration : file.classes) {
            out.push_back(declaration.fullName);
        }
        return out;
    }

    names class_names(std::string_view source) {
        return class_names(csharp::read_source(source));
    }

    /// The names of the scripts in 'sources', which are one project, sorted.
    names script_names(const std::vector<std::string_view> &sources) {
        std::vector<csharp::source_file> files = {};
        for (const std::string_view source : sources) {
            files.push_back(csharp::read_source(source));
        }
        csharp::find_script_classes(files);
        names out = {};
        for (const csharp::source_file &file : files) {
            for (const csharp::class_declaration &declaration : file.classes) {
                if (declaration.isScript) {
                    out.push_back(declaration.fullName);
                }
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    /// Which of 'sources' a person means by the class 'fullName'.
    std::vector<usize> files_of(const std::vector<std::string_view> &sources, std::string_view fullName) {
        std::vector<csharp::source_file> files = {};
        for (const std::string_view source : sources) {
            files.push_back(csharp::read_source(source));
        }
        return csharp::files_of_class(files, fullName);
    }
}

TEST_SUITE("editor/script_source") {

    /*---------------------------------------------------------------------------*/
    // Names

    TEST_CASE("read_source - every class of a file, with its line, bases and modifiers") {
        const csharp::source_file file = csharp::read_source(
          "using Conjure;\n"
          "\n"
          "namespace Game;\n"
          "\n"
          "[Tooltip(\"one\")] public sealed class Swing : ScriptBehaviour, IUsable\n"
          "{\n"
          "}\n"
          "\n"
          "internal abstract partial class\n"
          "    Door\n"
          "{\n"
          "}\n"
        );
        REQUIRE(file.classes.size() == 2);
        CHECK(file.classes[0].fullName == "Game.Swing");
        CHECK(file.classes[0].line == 5);
        CHECK(file.classes[0].baseNames == names{"ScriptBehaviour", "IUsable"});
        CHECK_FALSE(file.classes[0].isPartial);
        CHECK_FALSE(file.classes[0].isAbstract);
        CHECK(file.classes[1].fullName == "Game.Door");
        CHECK(file.classes[1].line == 10);
        CHECK(file.classes[1].baseNames.empty());
        CHECK(file.classes[1].isPartial);
        CHECK(file.classes[1].isAbstract);
        REQUIRE(file.usings.size() == 1);
        CHECK(file.usings[0].name == "Conjure");
    }

    TEST_CASE("read_source - both forms of a namespace, nested ones and none") {
        CHECK(class_names("namespace Studio.Game;\nclass A {}\nclass B {}") == names{"Studio.Game.A", "Studio.Game.B"});
        CHECK(class_names("namespace Studio.Game\n{\n class A {}\n}\nnamespace Other { class B {} }\nclass C {}") ==
          names{"Studio.Game.A", "Other.B", "C"});
        CHECK(class_names("namespace Studio { namespace Game { class A {} } class B {} }") ==
          names{"Studio.Game.A", "Studio.B"});
        CHECK(class_names("class A {}") == names{"A"});
        CHECK(class_names("// nothing declared").empty());
        CHECK(class_names("").empty());
    }

    TEST_CASE("read_source - a class in a class, struct, interface or record has the runtime's name") {
        CHECK(class_names("namespace Game; class Board { class Cell { class Mark {} } void Run() {} class Row {} }") ==
          names{"Game.Board", "Game.Board+Cell", "Game.Board+Cell+Mark", "Game.Board+Row"});
        CHECK(class_names("struct Data { class Inner {} } interface IThing { class Inner {} }") ==
          names{"Data+Inner", "IThing+Inner"});
        CHECK(class_names(
                "record Point(int X, int Y) { class Inner {} }\n"
                "record struct Pair { class Inner {} }\n"
                "public record class Whole { class Inner {} }\n"
                "class After {}"
              ) == names{"Point+Inner", "Pair+Inner", "Whole+Inner", "After"});
        CHECK(class_names("ref struct Span { class Inner {} } enum Mode : byte { A, B } class After {}") ==
          names{"Span+Inner", "After"});
    }

    TEST_CASE("read_source - type parameters are counted, and constraints are no classes") {
        const csharp::source_file file = csharp::read_source(
          "class Pool<T> where T : class, new() { class Item {} }\n"
          "class Map<[Key(1, 2)] TKey, TValue> : Pool<Dictionary<TKey, (int, int)>>, IMap<TKey, TValue>\n"
          "    where TKey : struct where TValue : class {}\n"
          "class Plain { T Make<T>() where T : class where T : new() => null; void Take<T>() where T : struct { } }\n"
          "class After : Outer<int>.Inner {}"
        );
        CHECK(class_names(file) == names{"Pool`1", "Pool`1+Item", "Map`2", "Plain", "After"});
        REQUIRE(file.classes.size() == 5);
        CHECK(file.classes[0].isGeneric);
        CHECK(file.classes[1].isGeneric);
        CHECK(file.classes[2].baseNames == names{"Pool`1", "IMap`2"});
        CHECK_FALSE(file.classes[3].isGeneric);
        CHECK(file.classes[4].baseNames == names{"Outer`1.Inner"});

        const csharp::source_file refStruct = csharp::read_source(
          "class Pool<T> where T : allows ref struct {\n"
          "  class Item : ScriptBehaviour {} ref struct Span { class In {} }\n"
          "}"
        );
        CHECK(class_names(refStruct) == names{"Pool`1", "Pool`1+Item", "Pool`1+Span+In"});
        REQUIRE(refStruct.classes.size() == 3);
        CHECK(refStruct.classes[1].isGeneric);
    }

    TEST_CASE("read_source - constructor parameters and base arguments belong to the header") {
        const csharp::source_file file = csharp::read_source(
          "class A(int size, string name = \"{\") : B(() => { Run(); }, size), IThing { class Inner {} }\n"
          "class Empty;\n"
          "class Last(int x);"
        );
        CHECK(class_names(file) == names{"A", "A+Inner", "Empty", "Last"});
        REQUIRE_FALSE(file.classes.empty());
        CHECK(file.classes[0].baseNames == names{"B", "IThing"});
    }

    TEST_CASE("read_source - names with '@', with letters outside ASCII, and words that only look like keywords") {
        CHECK(class_names("class @event {} class Ständer {} class subclass {}") ==
          names{"event", "Ständer", "subclass"});
        CHECK(class_names(
                "class A { int @class; int record = 1; bool B => record is { } r; int partial; string file; }\n"
                "class C {}"
              ) == names{"A", "C"});
        const csharp::source_file file = csharp::read_source("class A { int partial; string file; }\nclass B {}");
        REQUIRE(file.classes.size() == 2);
        CHECK_FALSE(file.classes[1].isPartial);
        CHECK_FALSE(file.classes[1].isFileLocal);
    }

    /*---------------------------------------------------------------------------*/
    // What is not code

    TEST_CASE("read_source - a class in a comment or a string is none") {
        CHECK(class_names("// class A {}\n/* class B {}\n class C {} */ class D {} /// class E {}") == names{"D"});
        const std::vector<std::string_view> literals = {
          R"("class X {")",
          R"("a \" class X { \\")",
          R"(@"C:\" + @"one "" class X {
              class Y {")",
          R"(u8"x" + "class X {"u8)",
          R"($"{{ class X {{ {Name("}")} {value:hh':'mm} {global::Game.A.B} {(a ? "}" : "{")} class X {{")",
          R"($@"{Name(@"}""")} class X "" {{")",
          R"(@$"C:\{name}\class X {{")",
          R"--("""class X { " "" {""")--",
          R"--("""
              class X { "" "
              """)--",
          R"--(""""
              """ class X {
              """")--",
          R"--($"""{Name("""}""")} class X  """)--",
          R"--($$"""{ class X {{Name("}")}} { """)--",
          R"('"' + '\'' + '{' + '\\' + '\u007B')",
        };
        for (const std::string_view literal : literals) {
            CAPTURE(literal);
            const std::string source = "class Before { object Text = " + std::string(literal) + "; }\nclass After {}";
            CHECK(class_names(source) == names{"Before", "After"});
        }
    }

    TEST_CASE("read_source - lines are counted through comments and strings") {
        const csharp::source_file file = csharp::read_source(
          "/* one\r\ntwo */\r\nclass A { string T = @\"x\r\ny\"; }\r\nclass B { string T = \"\"\"\r\n  z\r\n  \"\"\"; }"
          "\r\nclass C {}"
        );
        REQUIRE(file.classes.size() == 3);
        CHECK(file.classes[0].line == 3);
        CHECK(file.classes[1].line == 5);
        CHECK(file.classes[2].line == 8);
    }

    TEST_CASE("read_source - every branch of an #if counts, and none disturbs what follows") {
        CHECK(class_names(
                "namespace Game;\n"
                "#if FAST\n"
                "class Fast {}\n"
                "#elif SLOW\n"
                "class Slow {}\n"
                "#else // neither\n"
                "class Other {}\n"
                "#endif\n"
                "class After {}"
              ) == names{"Game.Fast", "Game.Slow", "Game.Other", "Game.After"});
        CHECK(class_names(
                "#if FAST\n"
                "class Fast : ScriptBehaviour {\n"
                "#else\n"
                "class Slow : ScriptBehaviour {\n"
                "#endif\n"
                "    class Inner {}\n"
                "}\n"
                "class After {}"
              ) == names{"Fast", "Slow", "Fast+Inner", "After"});
        CHECK(class_names(
                "  #  if FAST\n"
                "class Fast : ScriptBehaviour\n"
                "#else\n"
                "class Slow : ScriptBehaviour\n"
                "#endif\n"
                "{\n"
                "}\n"
                "#region don't { read \"this\n"
                "class After {}\n"
                "#endregion\n"
                "#pragma warning disable 1 // {"
              ) == names{"Fast", "Slow", "After"});
        const csharp::source_file file = csharp::read_source(
          "class A\n#if X\n : ScriptBehaviour\n#else\n : Other\n#endif\n{ }"
        );
        REQUIRE(file.classes.size() == 1);
        names bases = file.classes[0].baseNames;
        std::sort(bases.begin(), bases.end());
        CHECK(bases == names{"Other", "ScriptBehaviour"});
    }

    TEST_CASE("read_source - UTF-8 and UTF-16 with a byte order mark") {
        CHECK(class_names("\xEF\xBB\xBF" "class A {}") == names{"A"});
        const std::u16string units = core::str::to_utf16("namespace Game; class Ständer {}");
        std::string little = "\xFF\xFE";
        std::string big = "\xFE\xFF";
        for (const char16_t unit : units) {
            const char low = static_cast<char>(unit & 0xFF);
            const char high = static_cast<char>(unit >> 8);
            little += {low, high};
            big += {high, low};
        }
        CHECK(class_names(little) == names{"Game.Ständer"});
        CHECK(class_names(big) == names{"Game.Ständer"});
    }

    TEST_CASE("read_source - every space the C# compiler takes is one, between and beside the names") {
        const std::vector<std::string_view> spaces = {
            "\xC2\xA0", "\xE1\x9A\x80", "\xE2\x80\x80", "\xE2\x80\x8A", "\xE2\x80\xAF", "\xE2\x81\x9F",
            "\xE3\x80\x80", "\xEF\xBB\xBF",
        };
        for (const std::string_view space : spaces) {
            std::string source = "namespace Game;\n";
            source.append(space).append("class").append(space).append("Swing").append(space).append(":");
            source.append(space).append("ScriptBehaviour").append(space).append("{ }");
            CAPTURE(source);
            const csharp::source_file file = csharp::read_source(source);
            CHECK(class_names(file) == names{"Game.Swing"});
            REQUIRE_FALSE(file.classes.empty());
            CHECK(file.classes[0].line == 2);
            CHECK(file.classes[0].baseNames == names{"ScriptBehaviour"});
            CHECK(script_names({std::string_view(source)}) == names{"Game.Swing"});
        }
        // Letters that begin with the same bytes stay letters.
        CHECK(class_names("class \xC2\xAA {} class \xE3\x81\x82 {}") == names{"\xC2\xAA", "\xE3\x81\x82"});
    }

    TEST_CASE("read_source - a source that is not finished gives what can be read") {
        CHECK(class_names("namespace Game;\nclass Swing : ScriptBehaviour\n{\n  void Run() {\n    /* open") ==
          names{"Game.Swing"});
        CHECK(class_names("class Swing : ScriptBehaviour") == names{"Swing"});
        CHECK(class_names("class Swing : \npublic sealed class Door : ScriptBehaviour { }") == names{"Swing", "Door"});
        CHECK(script_names({"class Swing : \nclass Door : ScriptBehaviour { }"}) == names{"Door"});
        CHECK(class_names("class Swing : IFoo,\nstruct Hinge { class Pin {} }") == names{"Swing", "Hinge+Pin"});
        CHECK(class_names("class Swing { string A = \"open;\n char B = 'x;\n}\nclass Door {}") ==
          names{"Swing", "Door"});
        CHECK(class_names("class { } } } #endif\n#else\n#endif\nclass Door {}") == names{"Door"});
        // One '{' of an interpolated string after the other, deeper than any program needs.
        std::string deep = "class Before {} class A { string T = ";
        for (usize depth = 0; depth < 100000; ++depth) {
            deep += "$\"{";
        }
        CHECK(class_names(deep).front() == "Before");
    }

    /*---------------------------------------------------------------------------*/
    // Scripts

    TEST_CASE("find_script_classes - direct, by full name, through an alias and through the project's own classes") {
        CHECK(script_names({
                "using Conjure; namespace Game; public class Swing : ScriptBehaviour { } class Helper { }",
                "namespace Game; class Door : Conjure.ScriptBehaviour { }",
                "namespace Game; class Gate : global::Conjure.ScriptBehaviour { }",
                "using Base = Conjure.ScriptBehaviour; namespace Game; class Lamp : Base { }",
                "using Conjure; namespace Shared; public abstract class Enemy : ScriptBehaviour { }",
                "using Shared; namespace Game; class Slime : Walker { }",
                "using Shared; namespace Game; class Walker : Enemy, IUsable { }",
                "namespace Game; class Late : Shared.Enemy { } class Not : Unknown.Enemy2 { }",
              }) ==
          names{"Game.Door", "Game.Gate", "Game.Lamp", "Game.Late", "Game.Slime", "Game.Swing", "Game.Walker"});
    }

    TEST_CASE("find_script_classes - only what a component can name") {
        CHECK(script_names({
                "using Conjure;\n"
                "abstract class Base : ScriptBehaviour { }\n"
                "class Pool<T> : ScriptBehaviour { class Item : ScriptBehaviour { } }\n"
                "class Numbers : Pool<int> { }\n"
                "file class Hidden : ScriptBehaviour { }\n"
                "class Board : ScriptBehaviour { public class Cell : ScriptBehaviour { } }\n"
                "record Data : ScriptBehaviour;\n"
                "class Loop : Loop { } class Left : Right { } class Right : Left { }",
              }) == names{"Board", "Board+Cell", "Numbers"});
    }

    TEST_CASE("find_script_classes - each part of a partial class counts, wherever its base or 'abstract' stands") {
        CHECK(script_names({
                "using Conjure; namespace Game; partial class Player : ScriptBehaviour { }",
                "namespace Game; partial class Player { }",
                "using Conjure; namespace Game; partial class Actor : ScriptBehaviour { }",
                "namespace Game; abstract partial class Actor { }",
              }) == names{"Game.Player", "Game.Player"});
    }

    TEST_CASE("find_script_classes - a base is looked up as C# does: around the class, then in its usings") {
        const std::string_view scripts = "using Conjure; namespace Scripts { public class Base : ScriptBehaviour { } }";
        const std::string_view plain = "namespace Plain { public class Base { } }";
        CHECK(script_names({scripts, plain, "using Plain; namespace Game { class A : Base { } }"}) ==
          names{"Scripts.Base"});
        CHECK(script_names({scripts, plain, "using Scripts; namespace Game { class A : Base { } }"}) ==
          names{"Game.A", "Scripts.Base"});
        CHECK(script_names({scripts, plain, "using Scripts; namespace Plain.Inner { class A : Base { } }"}) ==
          names{"Scripts.Base"});
        CHECK(script_names({scripts, "global using Scripts;", "namespace Game { class A : Base { } }"}) ==
          names{"Game.A", "Scripts.Base"});
        // A using in Game.csproj shows in no source.
        CHECK(script_names({scripts, "namespace Game { class A : Base { } }"}) == names{"Game.A", "Scripts.Base"});
    }

    /*---------------------------------------------------------------------------*/
    // The file of a class

    TEST_CASE("files_of_class - the file that declares it, whatever the file or its other classes are called") {
        const std::vector<std::string_view> sources = {
            "using Conjure; namespace Game; class Door : ScriptBehaviour { }",
            "using Conjure; namespace Game; class Gate : ScriptBehaviour { class Bolt : ScriptBehaviour { } } "
            "class Swing : ScriptBehaviour { }",
            "namespace Other; class Swing { }",
        };
        CHECK(files_of(sources, "Game.Swing") == std::vector<usize>{1});
        CHECK(files_of(sources, "Game.Gate+Bolt") == std::vector<usize>{1});
        CHECK(files_of(sources, "Other.Swing") == std::vector<usize>{2});
        CHECK(files_of(sources, "Swing").empty());
        CHECK(files_of(sources, "").empty());
    }

    TEST_CASE("files_of_class - of a partial class the part that names its base, wherever it stands") {
        const std::string_view extra = "namespace Game; partial class Player : System.IDisposable { }";
        const std::string_view base = "using Conjure; namespace Game; partial class Player : Actor { }";
        const std::string_view actor = "using Conjure; namespace Game; abstract class Actor : ScriptBehaviour { }";
        CHECK(files_of({extra, base, actor}, "Game.Player") == std::vector<usize>{1});
        CHECK(files_of({base, actor, extra}, "Game.Player") == std::vector<usize>{0});
        // An abstract class is no script itself, but its base still says which part is meant.
        const std::string_view part = "namespace Game; partial class Actor : System.IDisposable { }";
        const std::string_view abstractBase =
          "using Conjure; namespace Game; abstract partial class Actor : ScriptBehaviour { }";
        CHECK(files_of({part, abstractBase}, "Game.Actor") == std::vector<usize>{1});
        // A base from a library, which the sources do not show: the part that names one.
        const std::string_view plain = "namespace Game; partial class Enemy { }";
        const std::string_view library = "namespace Game; partial class Enemy : Toolkit.EnemyBase { }";
        CHECK(files_of({plain, library}, "Game.Enemy") == std::vector<usize>{1});
        // No part names anything: the first.
        CHECK(files_of({"partial class Data { }", "partial class Data { }"}, "Data") == std::vector<usize>{0});
    }

    TEST_CASE("files_of_class - every file that declares the class whole, but no file-local one") {
        const std::string_view swing = "using Conjure; namespace Game; class Swing : ScriptBehaviour { }";
        CHECK(files_of({swing, "class Other { }", swing}, "Game.Swing") == std::vector<usize>{0, 2});
        CHECK(files_of({"namespace Game; file class Swing { }", swing}, "Game.Swing") == std::vector<usize>{1});
    }
}
