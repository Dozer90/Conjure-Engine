# A change to the implementation switches must not bring the second Radiance decoder back.
cmake_minimum_required(VERSION 3.28)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../../third_party/src/stb_impl.c" switches
    REGEX "^#(define STBI_NO_HDR|undef STBI_NO_HDR|include \"stb_image[.]h\")$"
)
if(NOT switches STREQUAL "#define STBI_NO_HDR;#include \"stb_image.h\"")
    message(FATAL_ERROR "Define STBI_NO_HDR before including stb_image.h in stb_impl.c")
endif()
