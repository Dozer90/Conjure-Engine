# text tests: one test_<header>.cpp per public header of conjure/text (docs/design/19_ui_system.md 3.2, 21.1). The
# fonts they read are built by hand (conjure/testing/truetype_builder.h), so no case needs a downloaded font. Every
# public header also compiles on its own.

if(NOT TARGET conjure::text)
    return()
endif()

# The fake glyph rasteriser (deterministic box glyphs) that the glyph pool's cases, and the UI's paint cases, install
# behind the text module's private rasteriser interface, so engine/src is on its include path. It stays out of the
# core test-support library, which links only conjure::core.
add_library(conjure_text_test_fakes STATIC
    support/fake_glyph_rasteriser.h
    support/fake_glyph_rasteriser.cpp
)
add_library(conjure::text_test_fakes ALIAS conjure_text_test_fakes)
target_include_directories(conjure_text_test_fakes
    PUBLIC
        "${PROJECT_SOURCE_DIR}/engine/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/support"
)
target_link_libraries(conjure_text_test_fakes
    PUBLIC
        conjure::text
        conjure::platform_defines
    PRIVATE
        conjure::warnings
        conjure::sanitizers
)
set_target_properties(conjure_text_test_fakes PROPERTIES FOLDER "Tests/Text")

conjure_add_test_module(text
    SOURCES
        test_byte_reader.cpp
        test_engine_content.cpp
        test_font_check.cpp
        test_font_document.cpp
        test_font_importer.cpp
        test_glyph_pool.cpp
        test_log_category.cpp
        test_opentype_font.cpp
        test_register.cpp
        test_text_layout.cpp
        text_test_support.h
    DEPS
        conjure::text_test_fakes
)

# The engine content (<bin>/engine) is installed beside every executable that links conjure_text; the cases that read
# it (test_engine_content.cpp, the engine font's case of test_opentype_font.cpp) find it next to this one.
target_compile_definitions(conjure_text_tests PRIVATE
    CONJURE_TEST_ENGINE_CONTENT_DIRECTORY="$<TARGET_FILE_DIR:conjure_text_tests>/engine"
)

conjure_header_check(conjure_text)
