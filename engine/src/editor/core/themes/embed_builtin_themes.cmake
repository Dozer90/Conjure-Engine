# Embeds the built-in editor themes (docs/design/04_editor.md 3.15) into conjure_editor_core. Run at build time by
# the custom command of engine/src/editor/CMakeLists.txt whenever a theme file or this script changes:
#
#   cmake -D CONJURE_THEME_FILES=<first.json|second.json|...> -D CONJURE_THEME_OUTPUT=<builtin_theme_data.cpp>
#         -P embed_builtin_themes.cmake
#
# CONJURE_THEME_FILES lists absolute paths separated by '|' (a character no file name on any platform the engine
# builds on may contain; a ';' list would be split into several arguments on the way here). The output implements
# engine/src/editor/core/builtin_theme_data.h: one constexpr byte array per file, in the given order, and the table
# files() returns. Bytes rather than a string literal: no delimiter, encoding or literal-length limit to worry about.

if(NOT CONJURE_THEME_FILES OR NOT CONJURE_THEME_OUTPUT)
    message(FATAL_ERROR "embed_builtin_themes.cmake needs CONJURE_THEME_FILES and CONJURE_THEME_OUTPUT")
endif()

string(REPLACE "|" ";" themeFiles "${CONJURE_THEME_FILES}")

set(arrays "")
set(table "")
set(fileCount 0)
foreach(themeFile IN LISTS themeFiles)
    if(NOT EXISTS "${themeFile}")
        message(FATAL_ERROR "embed_builtin_themes.cmake: theme file '${themeFile}' does not exist")
    endif()
    file(READ "${themeFile}" contents HEX)
    string(LENGTH "${contents}" hexLength)
    if(hexLength EQUAL 0)
        message(FATAL_ERROR "embed_builtin_themes.cmake: theme file '${themeFile}' is empty")
    endif()
    math(EXPR byteCount "${hexLength} / 2")

    # Sixteen bytes per line keeps every line of the generated file within the 120 columns of the style guide.
    set(lines "")
    set(offset 0)
    while(offset LESS hexLength)
        string(SUBSTRING "${contents}" ${offset} 32 chunk)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " chunk "${chunk}")
        string(STRIP "${chunk}" chunk)
        string(APPEND lines "            ${chunk}\n")
        math(EXPR offset "${offset} + 32")
    endwhile()

    get_filename_component(fileName "${themeFile}" NAME)
    string(APPEND arrays "        constexpr std::array<u8, ${byteCount}> FILE_${fileCount} = {\n${lines}        };\n\n")
    string(APPEND table "            theme_file{\"${fileName}\", FILE_${fileCount}},\n")
    math(EXPR fileCount "${fileCount} + 1")
endforeach()

set(source "// Generated at build time by engine/src/editor/core/themes/embed_builtin_themes.cmake from the built-in theme\n")
string(APPEND source "// files in engine/src/editor/core/themes; do not edit. Change a theme file instead.\n\n")
string(APPEND source "#include \"editor/core/builtin_theme_data.h\"\n\n")
string(APPEND source "#include <array>\n\n")
string(APPEND source "namespace conjure::editor::builtin_theme_data {\n\n")
string(APPEND source "    namespace {\n")
string(APPEND source "${arrays}")
string(APPEND source "        constexpr std::array<theme_file, ${fileCount}> FILES = {\n${table}        };\n")
string(APPEND source "    }\n\n")
string(APPEND source "    std::span<const theme_file> files() noexcept {\n")
string(APPEND source "        return FILES;\n")
string(APPEND source "    }\n")
string(APPEND source "}\n")

file(WRITE "${CONJURE_THEME_OUTPUT}" "${source}")
