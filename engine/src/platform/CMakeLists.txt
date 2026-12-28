# conjure_platform - window, event stream and input snapshot (docs/design/11_platform.md).
#
# The null backend is always built; the glfw backend (GLFW 3.4, a private dependency) only when
# CONJURE_PLATFORM_GLFW is ON. CONJURE_PLATFORM_HAS_GLFW tells platform.cpp which backends exist.

set(CONJURE_PLATFORM_INCLUDE_DIR "${PROJECT_SOURCE_DIR}/engine/include/conjure/platform")

set(CONJURE_PLATFORM_PUBLIC_HEADERS
    "${CONJURE_PLATFORM_INCLUDE_DIR}/backend.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/button_action.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/event.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/file_opener.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/file_picker.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/gamepad.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/input.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/input_state.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/key.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/log_category.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/monitor.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/motion.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/mouse_button.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/native_handle.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/null_backend.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/platform.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/platform_error.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/user_directories.h"
    "${CONJURE_PLATFORM_INCLUDE_DIR}/window.h"
)

set(CONJURE_PLATFORM_SOURCES
    content_scale.cpp
    content_scale.h
    enum_names.cpp
    event.cpp
    file_opener.cpp
    file_opener_internal.h
    file_picker.cpp
    file_picker_internal.h
    input.cpp
    input_state.cpp
    key_modifiers.h
    monitor_work_area.h
    null_backend.cpp
    platform.cpp
    platform_error.cpp
    user_directories.cpp
    user_directories_internal.h
)

# The operating-system halves of user_directories.h, motion.h, file_opener.h and file_picker.h are picked here, not
# with preprocessor guards, so each file is a plain translation unit of one system (macOS differs from Linux only inside
# the POSIX files). The Windows file picker is the system's COM dialog, and the file opener and the Documents folder ask
# its shell: ole32, shell32 and uuid ship with Windows.
set(CONJURE_PLATFORM_PRIVATE_DEPS "")
if(WIN32)
    list(APPEND CONJURE_PLATFORM_SOURCES
        file_opener_windows.cpp file_opener_windows.h file_picker_windows.cpp motion_windows.cpp
        user_directories_windows.cpp
    )
    list(APPEND CONJURE_PLATFORM_PRIVATE_DEPS ole32 shell32 uuid)
else()
    list(APPEND CONJURE_PLATFORM_SOURCES
        file_opener_posix.cpp file_picker_posix.cpp motion_posix.cpp user_directories_posix.cpp
    )
endif()

set(CONJURE_PLATFORM_HAS_GLFW 0)
if(CONJURE_PLATFORM_GLFW)
    list(APPEND CONJURE_PLATFORM_SOURCES
        glfw/cursor_mode.h
        glfw/glfw_context.cpp
        glfw/glfw_context.h
        glfw/glfw_native.cpp
        glfw/glfw_native.h
        glfw/glfw_vulkan.cpp
        glfw/glfw_window.cpp
        glfw/glfw_window.h
    )
    list(APPEND CONJURE_PLATFORM_PRIVATE_DEPS conjure::thirdparty::glfw)
    if(APPLE)
        # glfw_native.cpp hides the menu bar of a borderless fullscreen window through the Objective-C runtime.
        list(APPEND CONJURE_PLATFORM_PRIVATE_DEPS objc)
    endif()
    set(CONJURE_PLATFORM_HAS_GLFW 1)
endif()

conjure_add_module(platform
    PUBLIC_HEADERS
        ${CONJURE_PLATFORM_PUBLIC_HEADERS}
    SOURCES
        ${CONJURE_PLATFORM_SOURCES}
    PUBLIC_DEPS
        conjure::core
    PRIVATE_DEPS
        ${CONJURE_PLATFORM_PRIVATE_DEPS}
    PRIVATE_DEFINES
        CONJURE_PLATFORM_HAS_GLFW=${CONJURE_PLATFORM_HAS_GLFW}
)

# A unity build compiles these sources alone: they include <windows.h>, glfw_native.cpp through glfw3native.h (see
# conjure_apply_build_speed_options).
set_source_files_properties(
    file_opener_windows.cpp file_picker_windows.cpp motion_windows.cpp user_directories_windows.cpp
    glfw/glfw_native.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)
# glfw_vulkan.cpp declares the Vulkan types glfw3.h needs and defines VK_VERSION_1_0 before including it, which an
# earlier source of a unity batch would already have included without them.
set_source_files_properties(glfw/glfw_vulkan.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
