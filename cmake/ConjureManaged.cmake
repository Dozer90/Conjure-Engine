# Managed (C#) projects (docs/design/03_scripting.md 3.10).
#
#   conjure_add_managed_project(NAME <n> PROJECT <csproj> OUTPUT <dir> SOURCES <files...>
#                               [CONFIGURATION <Debug|Release>] [PROPERTIES <Name=Value>...]
#                               [DEPENDS <targets...>] [SKIP_SOURCES_CHECK] [CLEAN_OUTPUT])
#
#     Creates the target conjure_managed_<n> (part of ALL) that runs
#       dotnet build <csproj> -c <configuration> -o <dir> --artifacts-path <build>/artifacts/<n> --nologo -clp:NoSummary
#     (through CONJURE_DOTNET_COMMAND, below, so the .NET CLI sends no usage data)
#     behind a stamp file that depends on the listed SOURCES, the project file, every project file it reaches through
#     <ProjectReference> items (transitively; the project file and each of those are configure dependencies too, so
#     editing any of them, an added or removed reference included, re-runs configure), managed/Directory.Build.props,
#     global.json and the stamp files of the managed DEPENDS targets (so a rebuilt SDK rebuilds the projects compiled
#     against it), so an unchanged project costs nothing. A referenced project that does not exist is a configure error.
#     No globbing: SOURCES lists every file the csproj compiles (a referenced project's source files are inputs only
#     through SOURCES or the stamp of a DEPENDS target that builds it), and the CTest entry
#     conjure_managed_sources_match.<n> (label "managed") checks that the files the csproj's <Compile Include> items
#     name and SOURCES name the same files (SKIP_SOURCES_CHECK omits the entry when SOURCES deliberately covers more
#     than the project, such as referenced projects). The items are explicit files; the one wildcard item the check
#     expands is the game template's Include="assets/**/*.cs" Exclude="assets/**/bin/**;assets/**/obj/**" (every .cs
#     below assets/ that lies in no bin/ or obj/ folder), and any other wildcard is an error. The configuration
#     defaults to Debug for the Debug build type and Release otherwise. The dotnet program comes from
#     NetHost_DOTNET_EXECUTABLE (cmake/FindNetHost.cmake) or PATH; missing dotnet with CONJURE_BUILD_MANAGED=ON is a
#     configure error. dotnet runs from the source root, so the repository's global.json chooses the SDK wherever the
#     build tree lies, and the configure fails, naming the cause, when no SDK that file accepts is installed or the one
#     it selects is older than CONJURE_DOTNET_MIN_MAJOR; the configure prints the SDK in use. global.json is a configure
#     dependency and an input of every stamp, so a changed pin checks the SDK again and rebuilds the assemblies with it.
#
#     The build never passes ContinuousIntegrationBuild (code sweep F776): the debug information keeps the real
#     paths of this machine, so a debugger finds the sources without a mapping. Only an export sets the flag
#     (engine/src/engine/export_commands.cpp). The assemblies stay deterministic for unchanged checkout and
#     build-tree paths through <Deterministic> in managed/Directory.Build.props: the assembly records the path of
#     its .pdb below --artifacts-path, and the .pdb the paths of the sources.
#
#     -o redirects only the final assemblies; restore and the compile intermediates follow --artifacts-path,
#     one directory per managed target of this build tree, so concurrent build trees of one checkout
#     (AGENTS.md 4) and the variants of one project never share an obj/ and nothing lands in the source
#     tree. The CTest entry conjure_managed_source_tree_clean.<n> (label "managed", once per csproj) fails
#     when an obj/ or bin/ exists beside the project or any project it reaches through <ProjectReference> items.
#
#     On a multi-config generator the configuration follows $<CONFIG> and so does the stamp. The OUTPUT directory
#     is the caller's choice: a caller that wants one folder per configuration puts $<CONFIG> in it (managed/
#     CMakeLists.txt does for the SDK, so it lies beside the executables of bin/<Config>), and a caller that gives a
#     fixed folder shares it: building another configuration rebuilds the assemblies into it, so the last
#     configuration built is the one that folder holds (the rule the test discovery of the windows-vs presets
#     states, CMakePresets.json). An OUTPUT with $<CONFIG> is a generator expression: the target property
#     CONJURE_MANAGED_OUTPUT_DIR and CONJURE_MANAGED_<N>_OUTPUT_DIR hold it unexpanded, so read them only where
#     generator expressions are evaluated (a custom command, add_test, a compile definition), never with if(EXISTS)
#     or file().
#
#     CLEAN_OUTPUT empties OUTPUT before every build of the project (cmake -E rm -rf, as the export-flavoured SDK
#     build does with its folder), for an OUTPUT the project alone writes: a file an earlier build left there that
#     the project no longer produces (a referenced assembly the project now takes from elsewhere, code sweep F780)
#     does not survive. MSBuild's own incremental clean removes only files of the current build's artifacts path.
#
#     A call from a directory that include(ConjureManaged) does not enclose, where CONJURE_MANAGED_CMAKE_FILE,
#     CONJURE_DOTNET_EXECUTABLE or CONJURE_DOTNET_COMMAND reads empty, is a configure error.
#
# CONJURE_DOTNET_COMMAND is the command prefix of every dotnet command the build runs (#227): `cmake -E env` with
# DOTNET_CLI_TELEMETRY_OPTOUT=1 and DOTNET_NOLOGO=1, then the dotnet program, the same quiet environment the editor
# and the exporter give their dotnet commands (engine/src/engine/dotnet_sdk.cpp, export_commands.cpp). Building
# Conjure from source so sends no .NET CLI usage data whatever the builder's own environment says.
# tools/check_dotnet_telemetry.py fails on a dotnet command in the CMake files or the workflows without the opt-out.
#
#     Result variables: CONJURE_MANAGED_<N>_OUTPUT_DIR (the output directory) and the target properties
#     CONJURE_MANAGED_OUTPUT_DIR and CONJURE_MANAGED_STAMP (the stamp file) on conjure_managed_<n>.
#
# In script mode (cmake -P ConjureManaged.cmake -DCONJURE_MANAGED_CHECK_PROJECT=<csproj>
# -DCONJURE_MANAGED_CHECK_SOURCES=<a;b;c>) the file performs the sources check and exits non-zero on a
# mismatch; with -DCONJURE_MANAGED_CHECK_CLEAN=ON instead it performs the source-tree check.
# conjure_add_managed_project registers both invocations as CTest entries.

# Sets <outReferences> to the absolute paths of the projects <project> names in its <ProjectReference Include>
# items (direct references only), resolved against the directory of <project>.
function(conjure_managed_project_references project outReferences)
    file(READ "${project}" projectText)
    get_filename_component(projectDirectory "${project}" DIRECTORY)
    string(REGEX MATCHALL "<ProjectReference Include=\"[^\"]+\"" referenceItems "${projectText}")
    set(references "")
    foreach(item IN LISTS referenceItems)
        string(REGEX REPLACE "<ProjectReference Include=\"([^\"]+)\"" "\\1" relative "${item}")
        string(REPLACE "\\" "/" relative "${relative}")
        get_filename_component(referenced "${relative}" ABSOLUTE BASE_DIR "${projectDirectory}")
        list(APPEND references "${referenced}")
    endforeach()
    set(${outReferences} "${references}" PARENT_SCOPE)
endfunction()

# The clean check and the build stamp must cover the same projects. Start with the root in the visited list
# so shared references and cycles never queue a project twice. Script mode also reads the current project files.
function(conjure_managed_project_files project context outProjects)
    get_filename_component(projectPath "${project}" ABSOLUTE)
    set(projects "${projectPath}")
    set(pendingProjects "${projectPath}")
    while(pendingProjects)
        list(POP_FRONT pendingProjects visitedProject)
        conjure_managed_project_references("${visitedProject}" directReferences)
        foreach(referenced IN LISTS directReferences)
            if(NOT EXISTS "${referenced}")
                message(FATAL_ERROR "${context}: '${referenced}', referenced by '${visitedProject}', does not exist")
            endif()
            list(FIND projects "${referenced}" index)
            if(index EQUAL -1)
                list(APPEND projects "${referenced}")
                list(APPEND pendingProjects "${referenced}")
            endif()
        endforeach()
    endwhile()
    set(${outProjects} "${projects}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT CONJURE_MANAGED_CHECK_PROJECT)
        message(FATAL_ERROR "ConjureManaged.cmake -P needs -DCONJURE_MANAGED_CHECK_PROJECT=<csproj>")
    endif()
    get_filename_component(projectDirectory "${CONJURE_MANAGED_CHECK_PROJECT}" DIRECTORY)
    if(CONJURE_MANAGED_CHECK_CLEAN)
        conjure_managed_project_files("${CONJURE_MANAGED_CHECK_PROJECT}" "managed source tree check" projectFiles)
        set(polluted "")
        foreach(projectFile IN LISTS projectFiles)
            get_filename_component(directory "${projectFile}" DIRECTORY)
            foreach(name IN ITEMS obj bin)
                if(EXISTS "${directory}/${name}")
                    list(APPEND polluted "${directory}/${name}")
                endif()
            endforeach()
        endforeach()
        if(polluted)
            list(REMOVE_DUPLICATES polluted)
            message(FATAL_ERROR
                "managed build outputs in the source tree: ${polluted}\n"
                "dotnet writes beside the project unless it gets an ArtifactsPath; the engine's build trees and tests "
                "pass their own, managed/Directory.Build.props defaults to build/managed_artifacts for builds by hand."
            )
        endif()
        message(STATUS "managed source tree clean (${CONJURE_MANAGED_CHECK_PROJECT})")
        return()
    endif()
    file(READ "${CONJURE_MANAGED_CHECK_PROJECT}" projectText)
    # MSBuild separates the entries of an Include or Exclude with ';', which is CMake's list separator: it stands in
    # as the unit separator character while the items are matched, so each item stays one element of the match.
    string(ASCII 31 itemSeparator)
    string(REPLACE ";" "${itemSeparator}" projectText "${projectText}")
    string(REGEX MATCHALL "<Compile[ \t\r\n]+Include=\"[^\"]+\"[^>]*" compileItems "${projectText}")
    set(projectSources "")
    foreach(item IN LISTS compileItems)
        string(REGEX REPLACE "^<Compile[ \t\r\n]+Include=\"([^\"]+)\".*$" "\\1" include "${item}")
        string(REPLACE "${itemSeparator}" ";" include "${include}")
        if(NOT include MATCHES "[*?]")
            foreach(entry IN LISTS include)
                string(STRIP "${entry}" relative)
                if(relative STREQUAL "")
                    continue()
                endif()
                get_filename_component(absolute "${projectDirectory}/${relative}" ABSOLUTE)
                list(APPEND projectSources "${absolute}")
            endforeach()
            continue()
        endif()
        # The one wildcard item understood is the game template's (managed/Conjure.Templates/Game/Game.csproj):
        # every .cs file below assets/ except those in a folder named bin or obj, however deep.
        set(exclude "")
        if(item MATCHES "[ \t\r\n]Exclude=\"([^\"]*)\"")
            string(REPLACE "${itemSeparator}" ";" exclude "${CMAKE_MATCH_1}")
            string(REPLACE "\\" "/" exclude "${exclude}")
            list(SORT exclude)
        endif()
        if(NOT include STREQUAL "assets/**/*.cs" OR NOT exclude STREQUAL "assets/**/bin/**;assets/**/obj/**")
            string(REPLACE "${itemSeparator}" ";" itemText "${item}")
            message(FATAL_ERROR
                "managed sources of ${CONJURE_MANAGED_CHECK_PROJECT}: the check cannot expand the wildcard item "
                "'${itemText}>'; it understands explicit files and Include=\"assets/**/*.cs\" "
                "Exclude=\"assets/**/bin/**;assets/**/obj/**\" only"
            )
        endif()
        get_filename_component(globDirectory "${projectDirectory}" ABSOLUTE)
        file(GLOB_RECURSE globbed LIST_DIRECTORIES false FOLLOW_SYMLINKS RELATIVE "${globDirectory}"
            "${globDirectory}/assets/*.cs"
        )
        foreach(relative IN LISTS globbed)
            if(relative MATCHES "/(bin|obj)/")
                continue()
            endif()
            get_filename_component(absolute "${globDirectory}/${relative}" ABSOLUTE)
            list(APPEND projectSources "${absolute}")
        endforeach()
    endforeach()
    set(listedSources "")
    foreach(source IN LISTS CONJURE_MANAGED_CHECK_SOURCES)
        get_filename_component(absolute "${source}" ABSOLUTE)
        list(APPEND listedSources "${absolute}")
    endforeach()
    list(SORT projectSources)
    list(SORT listedSources)
    list(REMOVE_DUPLICATES projectSources)
    list(REMOVE_DUPLICATES listedSources)
    if(NOT projectSources STREQUAL listedSources)
        set(onlyProject ${projectSources})
        list(REMOVE_ITEM onlyProject ${listedSources})
        set(onlyCMake ${listedSources})
        list(REMOVE_ITEM onlyCMake ${projectSources})
        message(FATAL_ERROR
            "managed sources of ${CONJURE_MANAGED_CHECK_PROJECT} differ from the CMake SOURCES list\n"
            "  only in the csproj: ${onlyProject}\n"
            "  only in CMake:      ${onlyCMake}"
        )
    endif()
    message(STATUS "managed sources match (${CONJURE_MANAGED_CHECK_PROJECT})")
    return()
endif()

include_guard(GLOBAL)

set(CONJURE_MANAGED_CMAKE_FILE "${CMAKE_CURRENT_LIST_FILE}")

# dotnet: the host pack finder already looked for it; fall back to PATH.
if(NetHost_DOTNET_EXECUTABLE)
    set(CONJURE_DOTNET_EXECUTABLE "${NetHost_DOTNET_EXECUTABLE}")
else()
    find_program(CONJURE_DOTNET_EXECUTABLE NAMES dotnet)
endif()
if(NOT CONJURE_DOTNET_EXECUTABLE)
    message(FATAL_ERROR
        "CONJURE_BUILD_MANAGED is ON but no dotnet SDK was found; install the .NET ${CONJURE_DOTNET_MIN_MAJOR} SDK, "
        "set DOTNET_ROOT, or configure with -DCONJURE_BUILD_MANAGED=OFF"
    )
endif()
# Every dotnet command below and in managed/CMakeLists.txt starts with this prefix (#227, see the head of the file).
set(CONJURE_DOTNET_COMMAND
    "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 "${CONJURE_DOTNET_EXECUTABLE}"
)

# The SDK the managed build runs (code sweep F778): global.json at the repository root pins the major and lets the
# newest installed feature band of it win, and dotnet finds that file from its working directory, so the check runs
# from the source root as every dotnet build below does. A machine without such an SDK fails here, naming the cause,
# instead of on the first managed target; so does an SDK older than the host pack minimum (cmake/FindNetHost.cmake).
execute_process(
    COMMAND ${CONJURE_DOTNET_COMMAND} --version
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    RESULT_VARIABLE dotnetVersionResult
    OUTPUT_VARIABLE dotnetVersionOutput
    ERROR_VARIABLE dotnetVersionError
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_STRIP_TRAILING_WHITESPACE
)
if(NOT dotnetVersionResult EQUAL 0)
    message(FATAL_ERROR
        "CONJURE_BUILD_MANAGED is ON but '${CONJURE_DOTNET_EXECUTABLE} --version' in ${PROJECT_SOURCE_DIR} failed "
        "(${dotnetVersionResult}): ${dotnetVersionError}${dotnetVersionOutput}\n"
        "The SDK global.json names (a later feature band of the same major will do) is not installed; install the "
        ".NET ${CONJURE_DOTNET_MIN_MAJOR} SDK, set DOTNET_ROOT, or configure with -DCONJURE_BUILD_MANAGED=OFF"
    )
endif()
if(NOT dotnetVersionOutput MATCHES "^([0-9]+)\\.[0-9]+\\.[0-9]+")
    message(FATAL_ERROR
        "CONJURE_BUILD_MANAGED is ON but '${CONJURE_DOTNET_EXECUTABLE} --version' in ${PROJECT_SOURCE_DIR} printed "
        "no SDK version: '${dotnetVersionOutput}'"
    )
endif()
if(CMAKE_MATCH_1 LESS CONJURE_DOTNET_MIN_MAJOR)
    message(FATAL_ERROR
        "CONJURE_BUILD_MANAGED is ON but the dotnet SDK in use is ${dotnetVersionOutput}; the managed projects "
        "need the .NET ${CONJURE_DOTNET_MIN_MAJOR} SDK (global.json)"
    )
endif()
message(STATUS "Managed build uses the .NET SDK ${dotnetVersionOutput}")

# A changed pin re-runs this check, and every stamp below lists the file, so the assemblies follow the SDK it
# selects. Without the file there is nothing to depend on (a dependency on a missing file re-runs every configure).
set(CONJURE_DOTNET_GLOBAL_JSON "${PROJECT_SOURCE_DIR}/global.json")
if(EXISTS "${CONJURE_DOTNET_GLOBAL_JSON}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CONJURE_DOTNET_GLOBAL_JSON}")
else()
    set(CONJURE_DOTNET_GLOBAL_JSON "")
endif()

function(conjure_add_managed_project)
    set(options SKIP_SOURCES_CHECK CLEAN_OUTPUT)
    set(oneValueArgs NAME PROJECT OUTPUT CONFIGURATION)
    set(multiValueArgs SOURCES PROPERTIES DEPENDS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "conjure_add_managed_project: unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    foreach(required NAME PROJECT OUTPUT SOURCES)
        if(NOT ARG_${required})
            message(FATAL_ERROR "conjure_add_managed_project: ${required} is required")
        endif()
    endforeach()
    # The include sets these as variables of the directory that includes this file, once (include_guard(GLOBAL)),
    # while the function is visible everywhere. Called from a directory the include does not enclose, they read empty:
    # the build step would only touch its stamp and both CTest entries would run 'cmake -P ""' and pass without
    # checking anything, so the configure stops instead.
    if(NOT CONJURE_MANAGED_CMAKE_FILE OR NOT CONJURE_DOTNET_EXECUTABLE OR NOT CONJURE_DOTNET_COMMAND)
        message(FATAL_ERROR "conjure_add_managed_project(${ARG_NAME}): CONJURE_MANAGED_CMAKE_FILE, "
            "CONJURE_DOTNET_EXECUTABLE or CONJURE_DOTNET_COMMAND is empty in ${CMAKE_CURRENT_SOURCE_DIR}; "
            "include(ConjureManaged) in a directory that encloses it (the root CMakeLists.txt does)")
    endif()
    # dotnet build runs from the source root (global.json), so a relative OUTPUT keeps its old meaning only as an
    # absolute path below the current binary directory.
    get_filename_component(ARG_OUTPUT "${ARG_OUTPUT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")

    get_filename_component(projectPath "${ARG_PROJECT}" ABSOLUTE)
    if(NOT EXISTS "${projectPath}")
        message(FATAL_ERROR "conjure_add_managed_project(${ARG_NAME}): project '${projectPath}' does not exist")
    endif()
    # dotnet build compiles every project reachable through <ProjectReference> items, so each of their project
    # files is an input of the stamp. Every project file visited is a configure dependency as well: a reference
    # added or removed in any of them re-runs configure and with it this walk.
    conjure_managed_project_files("${projectPath}" "conjure_add_managed_project(${ARG_NAME})" projectFiles)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${projectFiles})
    set(sources "")
    foreach(source IN LISTS ARG_SOURCES)
        get_filename_component(absolute "${source}" ABSOLUTE)
        if(NOT EXISTS "${absolute}")
            message(FATAL_ERROR "conjure_add_managed_project(${ARG_NAME}): source '${absolute}' does not exist")
        endif()
        list(APPEND sources "${absolute}")
    endforeach()

    if(NOT ARG_CONFIGURATION)
        set(ARG_CONFIGURATION "$<IF:$<CONFIG:Debug>,Debug,Release>")
    endif()
    set(propertyArguments "")
    foreach(property IN LISTS ARG_PROPERTIES)
        list(APPEND propertyArguments "-p:${property}")
    endforeach()

    set(target "conjure_managed_${ARG_NAME}")
    # One stamp per configuration on multi-config generators: the dotnet configuration follows $<CONFIG>,
    # so a configuration-independent stamp would leave the shared OUTPUT holding the assemblies of
    # whichever configuration was built first.
    if(CMAKE_CONFIGURATION_TYPES)
        set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}.$<CONFIG>.stamp")
    else()
        set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}.stamp")
    endif()
    set(artifactsDirectory "${CMAKE_CURRENT_BINARY_DIR}/artifacts/${ARG_NAME}")
    set(propsFile "${PROJECT_SOURCE_DIR}/managed/Directory.Build.props")

    # A target-level DEPENDS only orders the builds: the file-level dependency on the stamp of each
    # managed dependency is what makes an SDK change rebuild the projects compiled against it. Targets
    # without the property (native ones) contribute nothing here.
    set(dependencyStamps "")
    foreach(dependency IN LISTS ARG_DEPENDS)
        if(TARGET ${dependency})
            get_target_property(dependencyStamp ${dependency} CONJURE_MANAGED_STAMP)
            if(dependencyStamp)
                list(APPEND dependencyStamps "${dependencyStamp}")
            endif()
        endif()
    endforeach()
    # A referenced project file may also be listed in SOURCES; each input is named once.
    set(stampInputs ${sources} ${projectFiles} "${propsFile}" ${CONJURE_DOTNET_GLOBAL_JSON} ${dependencyStamps})
    list(REMOVE_DUPLICATES stampInputs)

    set(cleanOutputCommand "")
    if(ARG_CLEAN_OUTPUT)
        set(cleanOutputCommand COMMAND "${CMAKE_COMMAND}" -E rm -rf "${ARG_OUTPUT}")
    endif()

    add_custom_command(
        OUTPUT "${stamp}"
        ${cleanOutputCommand}
        COMMAND ${CONJURE_DOTNET_COMMAND} build "${projectPath}"
                -c "${ARG_CONFIGURATION}" -o "${ARG_OUTPUT}" --artifacts-path "${artifactsDirectory}"
                --nologo -clp:NoSummary ${propertyArguments}
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS ${stampInputs} ${ARG_DEPENDS}
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        COMMENT "dotnet build ${ARG_NAME} (${ARG_CONFIGURATION}) -> ${ARG_OUTPUT}"
        VERBATIM
    )
    add_custom_target(${target} ALL DEPENDS "${stamp}")
    set_target_properties(${target} PROPERTIES
        FOLDER "Managed"
        CONJURE_MANAGED_OUTPUT_DIR "${ARG_OUTPUT}"
        CONJURE_MANAGED_STAMP "${stamp}"
    )
    if(ARG_DEPENDS)
        add_dependencies(${target} ${ARG_DEPENDS})
    endif()

    string(TOUPPER "${ARG_NAME}" upperName)
    set(CONJURE_MANAGED_${upperName}_OUTPUT_DIR "${ARG_OUTPUT}" PARENT_SCOPE)

    if(CONJURE_BUILD_TESTS AND NOT ARG_SKIP_SOURCES_CHECK)
        string(REPLACE ";" "\\;" escapedSources "${sources}")
        add_test(NAME "conjure_managed_sources_match.${ARG_NAME}"
            COMMAND "${CMAKE_COMMAND}"
                "-DCONJURE_MANAGED_CHECK_PROJECT=${projectPath}"
                "-DCONJURE_MANAGED_CHECK_SOURCES=${escapedSources}"
                -P "${CONJURE_MANAGED_CMAKE_FILE}"
        )
        set_tests_properties("conjure_managed_sources_match.${ARG_NAME}" PROPERTIES LABELS "managed" TIMEOUT 60)
    endif()
    if(CONJURE_BUILD_TESTS)
        # One entry per project file, named after the first target that builds it (the variants of one
        # project would otherwise register the same check three times).
        string(MAKE_C_IDENTIFIER "${projectPath}" projectKey)
        get_property(cleanCheckRegistered GLOBAL PROPERTY "CONJURE_MANAGED_CLEAN_CHECK_${projectKey}")
        if(NOT cleanCheckRegistered)
            set_property(GLOBAL PROPERTY "CONJURE_MANAGED_CLEAN_CHECK_${projectKey}" ON)
            add_test(NAME "conjure_managed_source_tree_clean.${ARG_NAME}"
                COMMAND "${CMAKE_COMMAND}"
                    "-DCONJURE_MANAGED_CHECK_PROJECT=${projectPath}"
                    -DCONJURE_MANAGED_CHECK_CLEAN=ON
                    -P "${CONJURE_MANAGED_CMAKE_FILE}"
            )
            set_tests_properties("conjure_managed_source_tree_clean.${ARG_NAME}" PROPERTIES LABELS "managed" TIMEOUT 60)
        endif()
    endif()
endfunction()
