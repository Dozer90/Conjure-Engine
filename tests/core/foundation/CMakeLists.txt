conjure_add_test_module(core_foundation
    SOURCES
        test_assert.cpp
        test_enum_flags.cpp
        test_error.cpp
        test_hash.cpp
        test_log.cpp
        test_native_path.cpp
        test_result.cpp
        test_uuid.cpp
)

# The case "regression - code sweep F613 ..." of test_log.cpp: a Distribution build, and every build of a tree whose
# binaries ship (CONJURE_TRIM_BUILD_PATHS, ticket #101), embed no absolute source path
# (cmake/ConjureDistributionPaths.cmake); other builds keep it.
target_compile_definitions(conjure_core_foundation_tests PRIVATE
    "CONJURE_TEST_TRIMMED_PATHS=$<IF:$<OR:$<CONFIG:Distribution>,$<BOOL:${CONJURE_TRIM_BUILD_PATHS}>>,1,0>"
)
