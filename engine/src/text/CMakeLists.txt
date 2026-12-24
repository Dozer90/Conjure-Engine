# conjure_text - fonts and text for the game UI and, later, world text (docs/design/19_ui_system.md 3.1, 12). Depends
# on conjure::core and conjure::assets; no FreeType (the conjure_freetype component is loaded at run time, 12.1.15).
# U0 holds the skeleton: the log category and the ImGui-free OpenType reader and font check moved out of the editor
# kit (3.5), which the kit's typography and code ligatures now use. U1 adds kerning to the reader and the font
# document (12.1.2), whose parser reads yyjson directly (privately): core::json keeps no positions, and every
# diagnostic names the line of its member; then the font importers, the cooked font family, single-line layout and
# the asset registration (12.1.14, 12.2); then the DYNAMIC glyph pool and the internal rasteriser interface the
# component is installed behind (12.1.7, 12.1.8), and the bake of RASTER and SDF families through that interface
# (12.1.3). Linking conjure::thirdparty::engine_content installs <bin>/engine (the engine font behind the engine://
# mount, 12.8) before any executable that links the module is built. freetype/ builds the conjure_freetype component
# itself; conjure_text depends on it without linking it, so every executable that links the module finds the library
# next to it.

conjure_add_module(text
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/byte_reader.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/font_check.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/font_document.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/glyph_atlas.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/glyph_pool.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/log_category.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/opentype_font.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/register.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/text/text_layout.h
    SOURCES
        font_check.cpp
        font_document.cpp
        font_family.cpp
        font_family_data.h
        font_file_importer.cpp
        font_importer.cpp
        font_importers.h
        font_licence.cpp
        glyph_atlas.cpp
        glyph_bake.cpp
        glyph_bake.h
        glyph_pool.cpp
        glyph_rasteriser.cpp
        glyph_rasteriser.h
        layout_cache.cpp
        log_category.cpp
        opentype_font.cpp
        register.cpp
    PUBLIC_DEPS
        conjure::core
        conjure::assets
    PRIVATE_DEPS
        conjure::thirdparty::engine_content
        conjure::thirdparty::yyjson
)

add_subdirectory(freetype)
add_dependencies(conjure_text conjure_freetype)
