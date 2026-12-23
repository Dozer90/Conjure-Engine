# core/system - child processes, shared libraries, the runtime-loading gate, cross-process file locks, the running
# executable's directory, COM set-up and RGBA8 images (PNG through stb).
#
# Links core/jobs privately: the pipe readers of a child process are jobs::dedicated_threads, so this
# area creates no std::thread of its own (docs/design/10_core.md C2 and C4). Links core/vfs privately: the
# runtime-loading gate reads a component's bytes for its identity through a native file system
# (docs/CONVENTIONS.md section 9: file IO goes through core::vfs).
#
# The platform backends are selected here rather than with preprocessor guards so each file is a
# plain translation unit of one operating system.

set(CONJURE_CORE_SYSTEM_SOURCES
    dynamic_library.cpp
    executable_path.cpp
    file_lock.cpp
    image.cpp
    process.cpp
    runtime_loading.cpp
    system_internal.cpp
    system_internal.h
)

if(WIN32)
    list(APPEND CONJURE_CORE_SYSTEM_SOURCES
        com_scope_windows.cpp
        dynamic_library_windows.cpp
        executable_path_windows.cpp
        file_lock_windows.cpp
        process_windows.cpp
        win32_utils.cpp
        win32_utils.h
    )
else()
    list(APPEND CONJURE_CORE_SYSTEM_SOURCES
        com_scope_posix.cpp
        dynamic_library_posix.cpp
        executable_path_posix.cpp
        file_lock_posix.cpp
        posix_utils.cpp
        posix_utils.h
        process_posix.cpp
    )
endif()

# ole32: com_scope_windows.cpp (CoInitializeEx).
set(CONJURE_CORE_SYSTEM_PRIVATE_DEPS
    conjure::core_jobs
    conjure::core_vfs
    conjure::thirdparty::stb
)
if(WIN32)
    list(APPEND CONJURE_CORE_SYSTEM_PRIVATE_DEPS ole32)
endif()

conjure_add_core_area(system
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/com_scope.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/dynamic_library.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/executable_path.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/file_lock.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/image.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/process.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/runtime_loading.h
    SOURCES
        ${CONJURE_CORE_SYSTEM_SOURCES}
    PUBLIC_DEPS
        conjure::core_foundation
    PRIVATE_DEPS
        ${CONJURE_CORE_SYSTEM_PRIVATE_DEPS}
)

# A unity build compiles these sources alone: they include <windows.h> (see
# conjure_apply_build_speed_options).
set_source_files_properties(
    com_scope_windows.cpp dynamic_library_windows.cpp executable_path_windows.cpp file_lock_windows.cpp
    process_windows.cpp win32_utils.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

# With GCC a unity build compiles process_posix.cpp alone: it defines a class with a member whose type is in the
# file's anonymous namespace, which GCC reports (-Wsubobject-linkage) once the source is part of a unity source (see
# conjure_apply_build_speed_options).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_source_files_properties(process_posix.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
endif()
