# Compare the public files on disk with the inputs of conjure_abi_identity (code sweep F774).
# Only this CTest reads the directory tree. The build still lists every input explicitly.
cmake_minimum_required(VERSION 3.28)

file(GLOB_RECURSE expected RELATIVE "${CONJURE_INCLUDE_ROOT}"
    "${CONJURE_INCLUDE_ROOT}/*.h"
    "${CONJURE_INCLUDE_ROOT}/*.inl"
)
foreach(directory IN LISTS CONJURE_ABI_EXCLUDED_DIRECTORIES)
    list(FILTER expected EXCLUDE REGEX "^conjure/${directory}/")
endforeach()

file(STRINGS "${CONJURE_ABI_HEADER_LIST}" registered ENCODING UTF-8)
foreach(header IN LISTS registered)
    file(RELATIVE_PATH relative "${CONJURE_INCLUDE_ROOT}" "${header}")
    if(NOT relative IN_LIST expected)
        message(SEND_ERROR "Unexpected or repeated ABI header '${relative}'")
    endif()
    list(REMOVE_ITEM expected "${relative}")
endforeach()
if(expected)
    list(JOIN expected "\n  " missing)
    message(FATAL_ERROR "Headers missing from the module ABI hash:\n  ${missing}")
endif()
