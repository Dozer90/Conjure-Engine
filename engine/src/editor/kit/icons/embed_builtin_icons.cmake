# Embeds the built-in icons of the widget kit (docs/design/04b_editor_widget_kit.md 3.16.6) into conjure_editor_kit.
# Run at build time by the custom command of engine/src/editor/CMakeLists.txt whenever an icon file or this script
# changes, as core/themes/embed_builtin_themes.cmake embeds the built-in themes:
#
#   cmake -D CONJURE_ICON_DIR=<folder> -D CONJURE_ICON_FILES=<first.svg|second.svg|...>
#         -D CONJURE_ICON_OUTPUT=<builtin_icon_data.cpp> -P embed_builtin_icons.cmake
#
# CONJURE_ICON_FILES lists file names in CONJURE_ICON_DIR, separated by '|'. The folder is passed once: with a path per
# icon, the command passed the 8,191 characters Windows allows as soon as the checkout's own path was long. An icon's
# name is its file name without ".svg"
# ("tool.select.svg" is the icon "tool.select"). The output implements engine/src/editor/kit/builtin_icon_data.h: one
# constexpr byte array per file, in the given order, the table files() returns and the names names() returns.

if(NOT CONJURE_ICON_DIR OR NOT CONJURE_ICON_FILES OR NOT CONJURE_ICON_OUTPUT)
    message(FATAL_ERROR "embed_builtin_icons.cmake needs CONJURE_ICON_DIR, CONJURE_ICON_FILES and CONJURE_ICON_OUTPUT")
endif()

string(REPLACE "|" ";" iconFiles "${CONJURE_ICON_FILES}")

set(arrays "")
set(table "")
set(names "")
set(fileCount 0)
foreach(iconName IN LISTS iconFiles)
    set(iconFile "${CONJURE_ICON_DIR}/${iconName}")
    if(NOT EXISTS "${iconFile}")
        message(FATAL_ERROR "embed_builtin_icons.cmake: icon file '${iconFile}' does not exist")
    endif()
    file(READ "${iconFile}" contents HEX)
    string(LENGTH "${contents}" hexLength)
    if(hexLength EQUAL 0)
        message(FATAL_ERROR "embed_builtin_icons.cmake: icon file '${iconFile}' is empty")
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

    get_filename_component(fileName "${iconFile}" NAME)
    string(REGEX REPLACE "\\.svg$" "" iconName "${fileName}")
    string(APPEND arrays "        constexpr std::array<u8, ${byteCount}> FILE_${fileCount} = {\n${lines}        };\n\n")
    string(APPEND table "            icon_file{\"${iconName}\", FILE_${fileCount}},\n")
    string(APPEND names "            \"${iconName}\",\n")
    math(EXPR fileCount "${fileCount} + 1")
endforeach()

set(source "// Generated at build time by engine/src/editor/kit/icons/embed_builtin_icons.cmake from the built-in icon\n")
string(APPEND source "// files in engine/src/editor/kit/icons; do not edit. Change an icon file instead.\n\n")
string(APPEND source "#include \"editor/kit/builtin_icon_data.h\"\n\n")
string(APPEND source "#include <array>\n\n")
string(APPEND source "namespace conjure::editor::kit::builtin_icon_data {\n\n")
string(APPEND source "    namespace {\n")
string(APPEND source "${arrays}")
string(APPEND source "        constexpr std::array<icon_file, ${fileCount}> FILES = {\n${table}        };\n\n")
string(APPEND source "        constexpr std::array<std::string_view, ${fileCount}> NAMES = {\n${names}        };\n")
string(APPEND source "    }\n\n")
string(APPEND source "    std::span<const icon_file> files() noexcept {\n")
string(APPEND source "        return FILES;\n")
string(APPEND source "    }\n\n")
string(APPEND source "    std::span<const std::string_view> names() noexcept {\n")
string(APPEND source "        return NAMES;\n")
string(APPEND source "    }\n")
string(APPEND source "}\n")

file(WRITE "${CONJURE_ICON_OUTPUT}" "${source}")
