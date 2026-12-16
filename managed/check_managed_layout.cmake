# The managed SDK lies beside the executables (code sweep F199, managed/CMakeLists.txt).
#
#   cmake -DCONJURE_LAYOUT_EXECUTABLE_DIRECTORY=<folder of the executables of the configuration under test>
#         -DCONJURE_LAYOUT_SDK_DIRECTORY=<folder the managed SDK build of that configuration writes>
#         -P check_managed_layout.cmake
#
# Passes when <executables>/managed is the SDK folder and Conjure.Managed.dll and Conjure.Ui.dll are in it:
# scripting_subsystem.cpp defaults script_host_config::managedDirectory to <exe>/managed, so an executable finds the SDK
# only if the two agree, and Conjure.Managed loads Conjure.Ui from the same folder.

foreach(required CONJURE_LAYOUT_EXECUTABLE_DIRECTORY CONJURE_LAYOUT_SDK_DIRECTORY)
    if(NOT ${required})
        message(FATAL_ERROR "check_managed_layout.cmake: -D${required}=<folder> is required")
    endif()
endforeach()

cmake_path(SET expected NORMALIZE "${CONJURE_LAYOUT_EXECUTABLE_DIRECTORY}/managed")
cmake_path(SET actual NORMALIZE "${CONJURE_LAYOUT_SDK_DIRECTORY}")
if(NOT expected STREQUAL actual)
    message(FATAL_ERROR
        "the managed SDK is not beside the executables\n"
        "  executables look in: ${expected}\n"
        "  the SDK is built to: ${actual}"
    )
endif()
foreach(assembly IN ITEMS Conjure.Managed.dll Conjure.Ui.dll)
    if(NOT EXISTS "${actual}/${assembly}")
        message(FATAL_ERROR "the managed SDK folder ${actual} holds no ${assembly} (build conjure_managed_sdk)")
    endif()
endforeach()
message(STATUS "managed SDK is beside the executables (${actual})")
