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
        test_freetype_component.cpp
        test_freetype_includes.cpp
        test_glyph_atlas.cpp
        test_glyph_bake.cpp
        test_glyph_pool.cpp
        test_log_category.cpp
        test_opentype_font.cpp
        test_register.cpp
        test_text_layout.cpp
        freetype_test_support.h
        text_test_support.h
    DEPS
        conjure::text_test_fakes
)

# The [slow] cases (over a second in a Debug build): label them so the default presets, which exclude "slow", skip them
# and the nightly presets run them. doctest's discovery already registered every case; the side file adds the label to
# the cases whose name carries the tag.
set(textTagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_text_tests_tag_labels.cmake")
file(WRITE "${textTagLabelsFile}"
    "if(DEFINED conjure_text_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_text_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;text;slow\")\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${textTagLabelsFile}")

# The engine content (<bin>/engine) is installed beside every executable that links conjure_text; the cases that read
# it (test_engine_content.cpp, the engine font's case of test_opentype_font.cpp) find it next to this one.
target_compile_definitions(conjure_text_tests PRIVATE
    CONJURE_TEST_ENGINE_CONTENT_DIRECTORY="$<TARGET_FILE_DIR:conjure_text_tests>/engine"
)

# The conjure_freetype component (engine/src/text/freetype): the cases load the build's own library by its absolute
# path, and a second copy whose identity carries another interface hash, which the engine must refuse. The second copy
# is built into this folder, never next to the executables. The identity the engine expects comes from the
# component's generated header, and the committed glyph hashes from data/.
string(SHA256 alteredDigest "${CONJURE_FREETYPE_INTERFACE_HASH} altered")
string(SUBSTRING "${alteredDigest}" 0 16 alteredHash)
conjure_add_freetype_component(conjure_freetype_altered "${alteredHash}")
set_target_properties(conjure_freetype_altered PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/altered_component"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/altered_component"
    FOLDER "Tests/Text"
)
add_dependencies(conjure_text_tests conjure_freetype conjure_freetype_altered)
get_target_property(freetypeGenerated conjure_freetype CONJURE_FREETYPE_GENERATED_DIR)
target_include_directories(conjure_text_tests PRIVATE "${freetypeGenerated}")
target_compile_definitions(conjure_text_tests PRIVATE
    CONJURE_TEST_FREETYPE_COMPONENT="$<TARGET_FILE:conjure_freetype>"
    CONJURE_TEST_FREETYPE_ALTERED_COMPONENT="$<TARGET_FILE:conjure_freetype_altered>"
    CONJURE_TEST_TEXT_DATA_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/data"
    CONJURE_TEST_TEXT_SOURCE_DIRECTORY="${PROJECT_SOURCE_DIR}/engine/src/text"
    CONJURE_TEST_TEXT_INCLUDE_DIRECTORY="${PROJECT_SOURCE_DIR}/engine/include/conjure/text"
)

# The rules of engine/src/text/freetype/CMakeLists.txt, held to their names: a rule ignores a name that is no target.
conjure_require_dependency_rule(conjure_freetype conjure_shared conjure_core)
conjure_require_dependency_rule(conjure_shared conjure_thirdparty_freetype)

conjure_header_check(conjure_text)
