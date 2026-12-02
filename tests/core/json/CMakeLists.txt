conjure_add_test_module(core_json
    SOURCES
        test_document.cpp
        test_json.cpp
        test_value.cpp
        test_writer.cpp
    # test_document.cpp holds a file open and reads the flush count through core/vfs (document::write_file).
    DEPS
        conjure::core_vfs
)
