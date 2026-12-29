# Sample projects (docs/design/08_testing.md 7.2). Each listed sample has a CMakeLists.txt of its own, and a listed
# directory without one stops the configure. Samples that are data only and build nothing (stress_test) are not
# listed. The root adds this directory before tests/, which looks for the targets the samples declare
# (conjure_managed_feature_test_scripts).

# This directory is added before the root enables testing; the CTest entries of the samples need the flag themselves.
if(CONJURE_BUILD_TESTS)
    enable_testing()
endif()

set(CONJURE_SAMPLES
    feature_test
    games/grid_sweeper
)

foreach(sample IN LISTS CONJURE_SAMPLES)
    set(sampleDir "${CMAKE_CURRENT_SOURCE_DIR}/${sample}")
    if(NOT EXISTS "${sampleDir}/CMakeLists.txt")
        message(FATAL_ERROR "samples: CONJURE_SAMPLES lists '${sample}' but ${sampleDir}/CMakeLists.txt does not exist")
    endif()
    add_subdirectory("${sampleDir}")
endforeach()
