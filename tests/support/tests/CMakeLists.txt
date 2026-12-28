# Self-tests of the test support library (docs/design/08_testing.md 11): conjure_support_tests.
#
# conjure_support_child is a second doctest program the self-tests spawn through core::process
# (support_child_runner.h) to observe behaviour that cannot be asserted in-process: the exit code 77
# of an unmet precondition, a memory_guard, log_capture or gate macro that fails its case, an
# unexpected assert aborting, the start-up banner. It is never registered with CTest.

conjure_add_test_executable(conjure_support_child
    SOURCES
        support_child.cpp
)

# Exercise the Linux bindings runner on every host, without requiring a CLR or registering its deliberate failures.
conjure_add_test_executable(conjure_support_split_child
    SOURCES
        support_split_child.cpp
)
target_compile_definitions(conjure_support_split_child PRIVATE CONJURE_TEST_DOTNET_LAST=1)

conjure_add_test_module(support
    SOURCES
        support_child_runner.h
        test_allocation_scope.cpp
        test_approx.cpp
        test_assert_capture.cpp
        test_child_process.cpp
        test_doctest.cpp
        test_folder_link.cpp
        test_log_capture.cpp
        test_memory_guard.cpp
        test_rgbe.cpp
        test_script_package.cpp
        test_spin.cpp
        test_temp_directory.cpp
        test_test_assets.cpp
        test_test_environment.cpp
        test_tracked_global_new.cpp
        test_truetype_builder.cpp
        test_uninspectable_file.cpp
    DEPS
        conjure::core
    LABELS
        support
)

add_dependencies(conjure_support_tests conjure_support_child conjure_support_split_child)
target_compile_definitions(conjure_support_tests PRIVATE
    CONJURE_SUPPORT_CHILD_PATH="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_support_child>>"
    CONJURE_SUPPORT_SPLIT_CHILD_PATH="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_support_split_child>>"
)

# On Linux, the self-tests of tracked_global_new.cpp load two builds of one small shared library and run work
# on a thread each starts (#262): one outside the executables' directory stands in for code from outside the
# build (a graphics driver), whose threads' allocations are not counted; one in a folder below that directory
# is the build's own, whose are. They are loaded with dlopen, never linked.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)
    add_library(conjure_support_foreign_thread SHARED foreign_thread.cpp)
    add_library(conjure_support_build_thread SHARED foreign_thread.cpp)
    set_target_properties(conjure_support_foreign_thread PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/foreign_thread"
    )
    set_target_properties(conjure_support_build_thread PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/support_build_thread"
    )
    foreach(library conjure_support_foreign_thread conjure_support_build_thread)
        set_target_properties(${library} PROPERTIES CXX_VISIBILITY_PRESET hidden)
        target_include_directories(${library} PRIVATE "${PROJECT_SOURCE_DIR}/engine/include")
        target_link_libraries(${library} PRIVATE conjure::warnings Threads::Threads)
        add_dependencies(conjure_support_tests ${library})
    endforeach()
    target_compile_definitions(conjure_support_tests PRIVATE
        CONJURE_SUPPORT_FOREIGN_THREAD_PATH="$<TARGET_FILE:conjure_support_foreign_thread>"
        CONJURE_SUPPORT_BUILD_THREAD_PATH="$<TARGET_FILE:conjure_support_build_thread>"
    )
    target_link_libraries(conjure_support_tests PRIVATE ${CMAKE_DL_LIBS})

    # The isolated child models CoreCLR with the same library. Keep the thread-origin self-tests
    # in the parent on the ordinary allocation policy.
    add_dependencies(conjure_support_child conjure_support_foreign_thread conjure_support_build_thread)
    target_compile_definitions(conjure_support_child PRIVATE
        CONJURE_TEST_RUNTIME_LIBRARY="$<TARGET_FILE_NAME:conjure_support_foreign_thread>"
        CONJURE_SUPPORT_RUNTIME_PATH="$<TARGET_FILE:conjure_support_foreign_thread>"
        CONJURE_SUPPORT_BUILD_THREAD_PATH="$<TARGET_FILE:conjure_support_build_thread>"
    )
    target_link_libraries(conjure_support_child PRIVATE ${CMAKE_DL_LIBS})
endif()

# Self-tests of the engine-level support library (conjure_support_engine_tests); the directory skips
# itself when conjure::test_support_engine was not built.
add_subdirectory(engine)
