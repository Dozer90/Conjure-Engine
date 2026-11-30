# Holds the labels of the widget kit's suites to their tags in a build tree (tests/editor/CMakeLists.txt, the CTest
# entry editor.kit_labels), by listing what each selection finds with ctest -N:
#
# - -L golden (the nightly GPU golden jobs' selection, a regular expression) finds no case of the editor;
# - -L kit_visual finds the [kit_visual] cases, every one of them and no other;
# - -L kit_conformance finds the [kit_conformance] and [kit_visual] cases, every one of them, and no other but the
#   style checker's entries;
# - the filters of the test presets base-test and nightly-test (CMakePresets.json) leave every [kit_visual] case out.
#
# Script mode: cmake -DCONJURE_CTEST=<ctest> -DCONJURE_BUILD_DIR=<build tree> -DCONJURE_CONFIG=<configuration>
#   -DCONJURE_PRESETS=<CMakePresets.json> -P check_kit_labels.cmake

foreach(required IN ITEMS CONJURE_CTEST CONJURE_BUILD_DIR CONJURE_PRESETS)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "check_kit_labels: ${required} is not set")
    endif()
endforeach()

set(configArguments "")
if(NOT "${CONJURE_CONFIG}" STREQUAL "")
    set(configArguments -C "${CONJURE_CONFIG}")
endif()

# The names of the tests a ctest selection lists (its arguments after -N), in 'out'.
function(conjure_listed_tests out)
    execute_process(
        COMMAND "${CONJURE_CTEST}" --test-dir "${CONJURE_BUILD_DIR}" -N ${configArguments} ${ARGN}
        OUTPUT_VARIABLE listing
        ERROR_VARIABLE errors
        RESULT_VARIABLE code
    )
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "check_kit_labels: ctest -N ${ARGN} failed (${code}): ${errors}")
    endif()
    string(REGEX MATCHALL "Test +#[0-9]+: [^\n]*" lines "${listing}")
    set(names "")
    foreach(line IN LISTS lines)
        string(REGEX REPLACE "^Test +#[0-9]+: " "" name "${line}")
        list(APPEND names "${name}")
    endforeach()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

set(problems "")

conjure_listed_tests(golden -L golden)
foreach(name IN LISTS golden)
    if(name MATCHES "^editor\\.")
        string(APPEND problems "  -L golden selects the editor's case '${name}'\n")
    endif()
endforeach()

conjure_listed_tests(visual -L kit_visual)
conjure_listed_tests(visualTagged -R "\\[kit_visual\\]")
if(visualTagged STREQUAL "")
    string(APPEND problems "  no case carries the [kit_visual] tag\n")
endif()
if(NOT visual STREQUAL visualTagged)
    string(APPEND problems "  -L kit_visual lists '${visual}', the [kit_visual] cases are '${visualTagged}'\n")
endif()

conjure_listed_tests(conformance -L kit_conformance)
conjure_listed_tests(conformanceTagged -R "\\[kit_conformance\\]|\\[kit_visual\\]|^style\\.check(_tool)?$")
list(LENGTH conformanceTagged taggedCount)
if(taggedCount LESS 3)
    string(APPEND problems "  only ${taggedCount} cases carry the [kit_conformance] or [kit_visual] tag\n")
endif()
foreach(name IN LISTS conformance)
    list(FIND conformanceTagged "${name}" index)
    if(index EQUAL -1)
        string(APPEND problems "  -L kit_conformance selects '${name}', which carries no conformance tag\n")
    endif()
endforeach()
foreach(name IN LISTS conformanceTagged)
    list(FIND conformance "${name}" index)
    if(index EQUAL -1)
        string(APPEND problems "  '${name}' carries a conformance tag but not the kit_conformance label\n")
    endif()
endforeach()

file(READ "${CONJURE_PRESETS}" presets)
string(JSON presetCount LENGTH "${presets}" testPresets)
math(EXPR lastPreset "${presetCount} - 1")
foreach(index RANGE ${lastPreset})
    string(JSON presetName GET "${presets}" testPresets ${index} name)
    if(NOT presetName STREQUAL "base-test" AND NOT presetName STREQUAL "nightly-test")
        continue()
    endif()
    string(JSON excluded ERROR_VARIABLE missing GET "${presets}" testPresets ${index} filter exclude label)
    if(missing)
        string(APPEND problems "  the test preset ${presetName} excludes no label\n")
        continue()
    endif()
    conjure_listed_tests(kept -LE "${excluded}")
    foreach(name IN LISTS kept)
        if(name MATCHES "\\[kit_visual\\]")
            string(APPEND problems "  the test preset ${presetName} (-LE \"${excluded}\") runs '${name}'\n")
        endif()
    endforeach()
endforeach()

if(NOT problems STREQUAL "")
    message(FATAL_ERROR "check_kit_labels: the kit's labels do not match their tags:\n${problems}")
endif()
list(LENGTH conformance conformanceCount)
list(LENGTH visual visualCount)
message(STATUS "check_kit_labels: ${conformanceCount} kit_conformance entries, ${visualCount} kit_visual")
