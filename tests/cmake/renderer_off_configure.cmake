# The configure of the engine itself with the renderer off (code sweep F038), run in script mode by the CTest entry
# build.renderer_off_configure (tests/cmake/CMakeLists.txt):
#
#   cmake -DCONJURE_SOURCE_DIR=<repository> -DCONJURE_PROBE_ROOT=<scratch folder> -DCONJURE_GENERATOR=<generator>
#         [-DCONJURE_GENERATOR_PLATFORM=<arch>] [-DCONJURE_GENERATOR_TOOLSET=<toolset>]
#         [-DCONJURE_GENERATOR_INSTANCE=<Visual Studio folder>] [-DCONJURE_MAKE_PROGRAM=<ninja>]
#         [-DCONJURE_C_COMPILER=<cc>] [-DCONJURE_CXX_COMPILER=<c++>] [-DCONJURE_BUILD_TYPE=<type>]
#         -P renderer_off_configure.cmake
#
# CONJURE_WITH_RENDERER=OFF removes the rhi module and with it conjure_engine, the runtime, the editor and the bindings,
# so a configure that still asks for the runtime or the editor would build no executable and say so in one STATUS line.
# The root CMakeLists.txt stops it instead, before any dependency is declared. Each case configures the repository
# itself into a scratch folder, afresh:
#
#   - runtime_only, editor_only and both: a configure with the renderer off and the runtime or the editor (or both) on
#     fails, names the options to switch off and no other, and never reaches FetchContent: include(FetchContent) in
#     third_party/CMakeLists.txt writes FETCHCONTENT_BASE_DIR into the cache, which CMake saves even when the configure
#     fails, so an entry there means the check ran after the dependencies were declared (and, in a tree with no
#     dependency sources, after they were downloaded);
#   - modules_only: the options the nightly renderer-off job passes get past that check. The case passes when the
#     configure does not print the renderer-off error and its cache holds FETCHCONTENT_BASE_DIR, so a configure that
#     stopped earlier for another reason does not pass it.
#
# Every case runs with FETCHCONTENT_FULLY_DISCONNECTED on, so nothing is downloaded whatever happens: modules_only stops
# at the first dependency the tree lacks. The text check for a "Downloading" or "Populating" line stays as a second
# guard. The nested configures detect the compilers like any configure (project() runs before the check), so they need
# the compilers' environment (a Visual Studio developer shell or vcvars on Windows): without it every case reports that
# the configure failed before the renderer-off check.
#
# A failing case reports the output of its configure.

foreach(required CONJURE_SOURCE_DIR CONJURE_PROBE_ROOT CONJURE_GENERATOR)
    if(NOT ${required})
        message(FATAL_ERROR "renderer_off_configure.cmake: -D${required}=<value> is required")
    endif()
endforeach()

# Configures the repository with the renderer off and RUNTIME / EDITOR (ON or OFF) as given. Sets <resultVariable> to
# the exit code and <outputVariable> to the text the configure printed, whitespace folded, since CMake wraps the text of
# an error at spaces.
function(probe_configure case runtime editor resultVariable outputVariable)
    set(build "${CONJURE_PROBE_ROOT}/${case}")
    file(REMOVE_RECURSE "${build}")
    set(arguments -S "${CONJURE_SOURCE_DIR}" -B "${build}" -G "${CONJURE_GENERATOR}"
        -DCONJURE_WITH_RENDERER=OFF -DCONJURE_WITH_PHYSICS=OFF -DCONJURE_WITH_AUDIO=OFF
        -DCONJURE_BUILD_RUNTIME=${runtime} -DCONJURE_BUILD_EDITOR=${editor}
        -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
    foreach(entry IN ITEMS GENERATOR_PLATFORM:-A GENERATOR_TOOLSET:-T
            GENERATOR_INSTANCE:-DCMAKE_GENERATOR_INSTANCE= MAKE_PROGRAM:-DCMAKE_MAKE_PROGRAM=
            C_COMPILER:-DCMAKE_C_COMPILER= CXX_COMPILER:-DCMAKE_CXX_COMPILER= BUILD_TYPE:-DCMAKE_BUILD_TYPE=)
        string(REGEX MATCH "^([A-Z_]+):(.*)$" unused "${entry}")
        set(variable CONJURE_${CMAKE_MATCH_1})
        set(flag "${CMAKE_MATCH_2}")
        if(NOT "${${variable}}" STREQUAL "")
            if(flag STREQUAL "-A" OR flag STREQUAL "-T")
                list(APPEND arguments ${flag} "${${variable}}")
            else()
                list(APPEND arguments "${flag}${${variable}}")
            endif()
        endif()
    endforeach()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" ${arguments}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errorOutput
    )
    string(REGEX REPLACE "[ \t\r\n]+" " " text "${output} ${errorOutput}")
    set(${resultVariable} "${result}" PARENT_SCOPE)
    set(${outputVariable} "${text}" PARENT_SCOPE)
endfunction()

set(rendererOffError "CONJURE_WITH_RENDERER is OFF, which removes the engine library")

# Sets <resultVariable> to TRUE when the configure of <case> got as far as include(FetchContent) (third_party/).
function(probe_reached_fetchcontent case resultVariable)
    set(cache "${CONJURE_PROBE_ROOT}/${case}/CMakeCache.txt")
    set(fetchEntries "")
    if(EXISTS "${cache}")
        file(STRINGS "${cache}" fetchEntries REGEX "^FETCHCONTENT_BASE_DIR:")
    endif()
    if(fetchEntries)
        set(${resultVariable} TRUE PARENT_SCOPE)
    else()
        set(${resultVariable} FALSE PARENT_SCOPE)
    endif()
endfunction()

# The messages project() prints when it cannot find or use a compiler.
string(CONCAT compilersFailedPattern
    "is not able to compile a simple test program|No CMAKE_(C|CXX)_COMPILER could be found|"
    "CMAKE_(C|CXX)_COMPILER not set|is not a full path (and was not found in the PATH|to an existing compiler tool)")

# Sets <resultVariable> to TRUE when the configure output says the compilers could not be found or used: project()
# failed, before the renderer-off check could run.
function(probe_compilers_failed text resultVariable)
    if(text MATCHES "${compilersFailedPattern}")
        set(${resultVariable} TRUE PARENT_SCOPE)
    else()
        set(${resultVariable} FALSE PARENT_SCOPE)
    endif()
endfunction()

string(CONCAT compilersFailedProblem
    "the nested configure failed before the renderer-off check (no compiler environment? run it from a Visual Studio "
    "developer shell or through tools/build.py --test)")

# The configure must fail with the renderer-off error, name the options to switch off (and no option it was not given
# on), and stop before FetchContent.
function(probe_expect_refusal case runtime editor expectedOptions unexpectedOptions)
    probe_configure(${case} ${runtime} ${editor} result text)
    probe_compilers_failed("${text}" compilersFailed)
    probe_reached_fetchcontent(${case} reachedFetchContent)
    set(problems "")
    if(compilersFailed)
        list(APPEND problems "${compilersFailedProblem}")
    else()
        if(result EQUAL 0)
            list(APPEND problems "the configure succeeded")
        endif()
        if(NOT text MATCHES "${rendererOffError}")
            list(APPEND problems "the renderer-off error was not printed")
        endif()
        foreach(option IN LISTS expectedOptions)
            if(NOT text MATCHES "Configure with[^.]* ${option}[ .]")
                list(APPEND problems "the error does not name ${option}")
            endif()
        endforeach()
        foreach(option IN LISTS unexpectedOptions)
            if(text MATCHES "Configure with[^.]* ${option}[ .]")
                list(APPEND problems "the error names ${option}, which was not on")
            endif()
        endforeach()
        if(reachedFetchContent)
            list(APPEND problems
                "the configure reached FetchContent (third_party/CMakeLists.txt) before the renderer-off check")
        endif()
        if(text MATCHES "Downloading|Populating")
            list(APPEND problems "the configure fetched something (a Downloading or Populating line)")
        endif()
    endif()
    if(problems)
        list(JOIN problems "; " joined)
        message(SEND_ERROR "case ${case}: ${joined}\n--- configure output ---\n${text}")
    else()
        message(STATUS "renderer_off_configure: ${case} stopped as expected")
    endif()
endfunction()

probe_expect_refusal(runtime_only ON OFF "-DCONJURE_BUILD_RUNTIME=OFF" "-DCONJURE_BUILD_EDITOR=OFF")
probe_expect_refusal(editor_only OFF ON "-DCONJURE_BUILD_EDITOR=OFF" "-DCONJURE_BUILD_RUNTIME=OFF")
probe_expect_refusal(both ON ON "-DCONJURE_BUILD_RUNTIME=OFF;-DCONJURE_BUILD_EDITOR=OFF" "")

# The configure must get past the check: no renderer-off error, and FetchContent reached.
probe_configure(modules_only OFF OFF result text)
probe_compilers_failed("${text}" compilersFailed)
probe_reached_fetchcontent(modules_only reachedFetchContent)
if(compilersFailed)
    message(SEND_ERROR "case modules_only: ${compilersFailedProblem}\n--- configure output ---\n${text}")
elseif(text MATCHES "${rendererOffError}")
    message(SEND_ERROR "case modules_only: the renderer-off error stopped a configure with the runtime and editor off"
        "\n--- configure output ---\n${text}")
elseif(NOT reachedFetchContent)
    message(SEND_ERROR "case modules_only: the configure stopped before FetchContent (third_party/CMakeLists.txt), so "
        "it never showed that it gets past the renderer-off check\n--- configure output ---\n${text}")
elseif(text MATCHES "Downloading|Populating")
    message(SEND_ERROR "case modules_only: the configure fetched something\n--- configure output ---\n${text}")
else()
    message(STATUS "renderer_off_configure: modules_only passed the renderer-off check")
endif()
