# conjure_editor (docs/design/04_editor.md 1.1, 3.1, 8; docs/design/07_modules.md 5): the executable of the
# editor. main.cpp parses the editor command line, builds an editor_application over an engine::application and
# runs it: the ImGui workspace with a window, or headless with --exec / --ai-port / --ai-stdio.
#
# The two editor libraries (conjure_editor_core, conjure_editor_ui) live in engine/src/editor and are declared
# through engine/CMakeLists.txt, so they are whole-archived into conjure_shared with every other module and the
# executable links conjure::shared and nothing else from the engine (R17): the one ImGui context, the renderer's
# ImGui backend and the editor workspace all live in the umbrella. The directory is reached only when
# CONJURE_BUILD_EDITOR is on (the root CMakeLists.txt forces it off in Distribution).
#
# On Windows the editor is two executables built from the same sources (04_editor.md D29, amending code sweep F541;
# ticket #295):
# - conjure_editor is a GUI-subsystem program in every configuration (WIN32_EXECUTABLE, with mainCRTStartup as the
#   entry point so main() stays). The Start menu, the desktop shortcut and the packages start it, and Windows opens no
#   console window beside it. Its standard streams still work when the program that starts it redirects them (a pipe
#   or a file), as the tools that drive a windowed editor do.
# - conjure_editor_cli is its console-subsystem twin. A shell waits for a console program, returns its exit code and
#   shows its standard streams, where PowerShell and the cmd prompt return at once from a GUI program (a batch file
#   waits, yet shows nothing it prints): terminals, scripts, CI and agents run --exec, --headless, --ai-stdio,
#   --export and --help through it.
# Building conjure_editor builds its twin too. Linux and macOS have no console window to hide, so conjure_editor is
# their one executable. The GUI editor does not attach to the console of a terminal that starts it: the shell has
# already returned, and a console it shares would deliver that terminal's Ctrl+C to the editor (D29).

if(NOT CONJURE_BUILD_EDITOR)
    return()
endif()

if(NOT TARGET conjure::editor_core OR NOT TARGET conjure::editor_ui OR NOT TARGET conjure::shared)
    message(STATUS "editor: the editor libraries are not available, conjure_editor skipped")
    return()
endif()

# The platform backend of editor_platform.h is selected here rather than with preprocessor guards, as the runtime
# does. On Windows the backend needs shell32 (CommandLineToArgvW) and user32 (MessageBoxW), and the manifest makes
# UTF-8 the process code page so the engine's narrow-string paths decode the UTF-8 arguments.
set(CONJURE_EDITOR_SOURCES
    src/main.cpp
    src/editor_platform.h
)
set(CONJURE_EDITOR_PLATFORM_LIBRARIES "")
if(WIN32)
    list(APPEND CONJURE_EDITOR_SOURCES
        src/editor_platform_windows.cpp
        src/conjure_editor.manifest
    )
    list(APPEND CONJURE_EDITOR_PLATFORM_LIBRARIES shell32 user32)
else()
    list(APPEND CONJURE_EDITOR_SOURCES src/editor_platform_posix.cpp)
endif()

# The application icon (docs/handbook/brand.md): on Windows a resource script compiles the generated .ico into the
# executable. The resource compiler looks for the .ico on its include path rather than next to the script, so the
# resources directory is added for this one source, and the .ico is a dependency so a regenerated icon relinks.
# Other platforms get the icon at run time from editor_ui (window::set_icon).
if(WIN32)
    set(editorResourceDirectory "${CMAKE_CURRENT_SOURCE_DIR}/resources")
    set(editorResourceScript "${editorResourceDirectory}/conjure_editor.rc")
    set_property(SOURCE "${editorResourceScript}" PROPERTY INCLUDE_DIRECTORIES "${editorResourceDirectory}")
    set_property(SOURCE "${editorResourceScript}" APPEND PROPERTY
        OBJECT_DEPENDS "${editorResourceDirectory}/conjure_editor.ico"
    )
endif()

# One executable of the editor from its sources, with its icon on Windows.
function(conjure_add_editor_executable name)
    conjure_add_executable(${name}
        SOURCES
            ${CONJURE_EDITOR_SOURCES}
        DEPS
            conjure::shared
            ${CONJURE_EDITOR_PLATFORM_LIBRARIES}
        DEFINES
            CONJURE_EDITOR_PROGRAM_NAME="${name}"
    )
    # libconjure_shared sits next to the executable in bin/, so the run path is the executable's own directory and a
    # moved bin/ keeps working (BUILD_RPATH adds to the build-tree entries CMake generates).
    set_target_properties(${name} PROPERTIES
        OUTPUT_NAME "${name}"
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
        BUILD_RPATH_USE_ORIGIN TRUE
    )
    if(APPLE)
        set_target_properties(${name} PROPERTIES
            BUILD_RPATH "@loader_path"
            INSTALL_RPATH "@loader_path"
        )
    endif()
    if(WIN32)
        target_sources(${name} PRIVATE "${editorResourceScript}")
    endif()
endfunction()

conjure_add_editor_executable(conjure_editor)
if(WIN32)
    conjure_add_editor_executable(conjure_editor_cli)
    set_target_properties(conjure_editor PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        target_link_options(conjure_editor PRIVATE /ENTRY:mainCRTStartup)
    endif()
    add_dependencies(conjure_editor conjure_editor_cli)
endif()
