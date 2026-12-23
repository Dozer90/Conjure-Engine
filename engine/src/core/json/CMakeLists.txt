# core/json - yyjson wrapper: value views, owning documents, streaming writer, canonical output.
#
# yyjson is a private dependency: it is included only from this directory's sources, never from
# the public headers, which carry opaque pointers instead.
#
# core_strings provides the portable decimal reader used for f32 round trips.
# core_vfs is linked privately for document::write_file, which replaces the file through
# vfs::write_native_file_atomic; vfs depends only on foundation, so no cycle is introduced.

conjure_add_core_area(json
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/json/document.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/json/json.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/json/value.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/json/writer.h
    SOURCES
        comparison_work.h
        document.cpp
        json.cpp
        json_internal.h
        value.cpp
        writer.cpp
    PUBLIC_DEPS
        conjure::core_foundation
    PRIVATE_DEPS
        conjure::core_strings
        conjure::core_vfs
        conjure::thirdparty::yyjson
)
