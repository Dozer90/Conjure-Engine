#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Which classes a project's C# sources declare and which of them are scripts, read from the text alone: the editor
// needs the answer before anything is compiled, and for sources that do not compile. No C# is evaluated, so every
// branch of an #if counts.
//
//   std::vector<csharp::source_file> files = {csharp::read_source(swing), csharp::read_source(door)};
//   csharp::find_script_classes(files);

namespace conjure::engine {

    struct project_script;

    /// <summary>
    /// What the Inspector, the Console and an export can say about a script entry without running any project code.
    /// Only MISSING offers Locate and Remove.
    /// </summary>
    enum class script_section_state : u8 {
        MISSING,
        NO_RUNTIME,
        COMPILING,
        FILE_ERROR,
        BUILD_ERROR,
        LEFT_OUT,
        UNUSABLE,
        CHANGED,
        NOT_RUNNING,
        LOADED,
        NOT_COMPILED,
    };

    /// <summary>
    /// What the sources, build and runtime know about one class. The loaded assembly may predate the sources.
    /// A class known only to the compiler or a list that could not be read leaves mayBeMissing false.
    /// </summary>
    struct script_section_facts {
        bool isDeclared = false;
        bool mayBeMissing = false;      // a complete list and no evidence of a declaration the reader missed
        bool hasRuntime = true;
        bool isCompiling = false;
        bool hasFileError = false;
        bool hasBuildError = false;
        bool isLeftOut = false;
        bool isCompiled = false;        // the compiler took this declaration and its result is known
        bool isUsable = false;          // the result includes the class as a script
        bool isChanged = false;
        bool isLoaded = false;
        bool isNotRunning = false;      // in Play, this entry has no live instance
    };

    /// <summary>
    /// The most useful status for the person editing or exporting a scene. A build in progress or one that failed
    /// cannot establish a class's absence. A loaded class can outlive the file it came from.
    /// </summary>
    [[nodiscard]] CONJURE_API script_section_state script_section_status(const script_section_facts &facts) noexcept;
}

namespace conjure::engine::csharp {

    /// <summary>
    /// One class declaration in a source file. A partial class can have one in each of several files.
    /// </summary>
    struct class_declaration {
        // As the runtime names it: Game.Swing, Game.Board+Cell for a class in a class, Game.Pool`1 for one with one
        // type parameter.
        std::string fullName = "";
        // What stands behind the colon, interfaces too, as written but without type arguments: "Pool`1".
        std::vector<std::string> baseNames = {};
        usize line = 0;    // of the name, from 1
        bool isPartial = false;
        bool isAbstract = false;
        bool isGeneric = false;     // it or a type around it has type parameters
        bool isFileLocal = false;   // "file class": no other file, and no component, can name it
        bool isScript = false;      // set by find_script_classes()
    };

    /// <summary>
    /// A namespace or an alias in scope when reading base class names.
    /// </summary>
    struct using_directive {
        std::string name = "";      // the namespace, or what the alias stands for
        std::string alias = "";     // "" for a namespace
        bool isGlobal = false;
    };

    /// <summary>
    /// The declarations a source yielded. An unfinished comment, string or scope or an unsupported escape in an
    /// identifier makes the list inconclusive. A complete scan makes no promise that the program compiles.
    /// </summary>
    struct source_file {
        std::vector<class_declaration> classes = {};    // in the order of their lines
        std::vector<using_directive> usings = {};
        bool isComplete = true;
    };

    /// <summary>
    /// The classes 'text' declares, those in namespaces, structs, interfaces and other classes too; records are left
    /// out, since none can be a script. 'text' is UTF-8, or UTF-16 with a byte order mark, as the C# compiler takes
    /// it. Text that is not valid C# gives what can be read of it.
    /// </summary>
    [[nodiscard]] CONJURE_API source_file read_source(std::string_view text);

    /// <summary>
    /// The declarations of a project's source. An unreadable file or one that no longer matches the asset scan
    /// leaves isComplete false, so that neither can make a class appear lost.
    /// </summary>
    [[nodiscard]] CONJURE_API source_file read_project_source(const project_script &script);

    /// <summary>
    /// Sets isScript on each class a script component can name: it derives from Conjure.ScriptBehaviour, directly or
    /// through other classes of 'files', and is neither abstract, generic nor file-local. 'files' are all sources of
    /// one project. Each part of a partial class counts, wherever its base is named. A class whose base comes from a
    /// library is not recognised, and constructors are not checked: the runtime skips a class without a public one that
    /// takes no parameters.
    /// </summary>
    CONJURE_API void find_script_classes(std::span<source_file> files);

    /// <summary>
    /// The files, as indices into 'files', a person means by the class 'fullName': the one that declares it; of a
    /// partial class the first whose part names the script base (abstract and generic classes too), else the first
    /// that names any base or interface (a base from a library is not recognised), else the first part. More than one
    /// only when several files declare the class whole, which does not compile. A file-local class is left out. Empty
    /// when no file declares the class.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<usize> files_of_class(
      std::span<const source_file> files,
      std::string_view fullName
    );
}
