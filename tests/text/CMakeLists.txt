# text tests: one test_<header>.cpp per public header of conjure/text (docs/design/19_ui_system.md 3.2, 21.1). The
# fonts they read are built by hand (conjure/testing/truetype_builder.h), so no case needs a downloaded font. Every
# public header also compiles on its own.

if(NOT TARGET conjure::text)
    return()
endif()

conjure_add_test_module(text
    SOURCES
        test_byte_reader.cpp
        test_font_check.cpp
        test_font_document.cpp
        test_font_importer.cpp
        test_log_category.cpp
        test_opentype_font.cpp
        test_register.cpp
        test_text_layout.cpp
        text_test_support.h
)

conjure_header_check(conjure_text)
