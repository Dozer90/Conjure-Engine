# The downloadable editor (ticket #101): install rules and CPack packages of an editor a game maker installs without
# building the source. The root CMakeLists.txt includes this file last, once every target exists.
#
# Two install components, one per kind of tree:
#
#   editor   a Development tree (the editor is on): conjure_editor (on Windows with its console twin
#            conjure_editor_cli, 04_editor.md D29) and conjure_shared, nethost.dll on Windows, fonts/, shaders/, the
#            engine content as engine/ (the read-only engine:// mount, docs/design/19_ui_system.md 12.8), the
#            export-flavoured managed SDK as managed/ (the installed editor runs its scripts from it and
#            project.export copies it), THIRD_PARTY_NOTICES.txt, LICENSE and NOTICE, and the Visual C++ runtime
#            DLLs the binaries import
#   player   a Distribution tree: what export step 5 copies into a game (conjure_runtime, conjure_shared, shaders/,
#            nethost.dll, THIRD_PARTY_NOTICES.txt and the Visual C++ runtime DLLs they import). The editor package
#            carries it as player/, which project.export uses when no distribution directory is given.
#
# Both carry the optional runtime components (conjure_freetype, 19_ui_system.md 12.1.15) with the notices of each,
# THIRD_PARTY_NOTICES.<component>.txt: the editor loads them itself, and export step 5 copies a component and its
# notices from player/ into a game whose content needs it.
#
# and a third, never part of a package: symbols, the .pdb files of the editor binaries (MSVC), which the packaging
# script zips into a download of its own.
#
# CPack builds the packages of the editor tree: a .zip and a per-user or per-machine NSIS installer on Windows
# (cmake/packaging/NSIS.template.in), a .tar.gz on Linux. CONJURE_PACKAGE_PLAYER_BUILD_DIR names the built
# Distribution tree whose player component goes into player/; tools/package_editor.py builds both trees, passes it,
# runs cpack, zips the symbols and smoke-tests the unpacked editor. It configures the Development tree with
# CONJURE_TRIM_BUILD_PATHS, so the editor's binaries and shaders name no path of the machine that built them (the
# Distribution player never does, code sweep F613), and with CONJURE_VERSION_LABEL. The file names follow
# Conjure-<version>-<platform>-<architecture>: Conjure-0.1.0-preview.1-windows-x64-setup.exe and .zip,
# Conjure-0.1.0-preview.1-linux-x64.tar.gz.
#
# Install rules are written for a single-config tree, where every executable and its folders lie in bin/: the
# packages come from the Ninja presets.

include_guard(GLOBAL)

include(ConjurePackagingChecks)

if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()
if(CONJURE_IS_MULTI_CONFIG)
    message(STATUS "packaging: a multi-config tree installs and packages nothing; use a single-config preset")
    return()
endif()

set(CONJURE_PACKAGE_PLAYER_BUILD_DIR "" CACHE PATH
    "A built Distribution build directory whose player component the editor packages carry as player/ (empty: the \
packages have no player/, and an export from the installed editor needs a distribution directory)")

# Where a single-config tree puts the executables, their shaders, fonts and notices (CMakeLists.txt).
set(conjurePackageBinDirectory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
get_property(conjurePackageNoticesFile GLOBAL PROPERTY CONJURE_NOTICES_FILE)
get_property(conjurePackageComponentNoticesFiles GLOBAL PROPERTY CONJURE_NOTICES_COMPONENT_FILES)
conjure_abi_runtime_facts(conjurePackageDynamicCrt conjurePackageAsan conjurePackageUbsan)

#------------------------------------------------------------------------------
# The Visual C++ runtime next to the installed binaries (ticket #218)
#------------------------------------------------------------------------------
# The DLLs an MSVC build imports are copied from the toolchain's redistributable folder after the binaries are
# installed, by the same script the Distribution build runs after linking (runtime/CMakeLists.txt): only what they
# import, read with dumpbin. Nothing happens for other toolchains or a build against the static runtime.
set(conjurePackageCrtDirectory "")
if(MSVC AND conjurePackageDynamicCrt)
    include("${PROJECT_SOURCE_DIR}/runtime/cmake/ConjureMsvcRuntime.cmake")
    conjure_msvc_find_crt_libraries(conjurePackageCrtLibraries)
    cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH conjurePackageCompilerDirectory)
    find_program(CONJURE_MSVC_DUMPBIN NAMES dumpbin HINTS "${conjurePackageCompilerDirectory}"
        DOC "The dumpbin that reads which Visual C++ runtime DLLs a binary imports (runtime/CMakeLists.txt)")
    if(conjurePackageCrtLibraries AND CONJURE_MSVC_DUMPBIN)
        list(GET conjurePackageCrtLibraries 0 conjurePackageFirstCrtLibrary)
        cmake_path(GET conjurePackageFirstCrtLibrary PARENT_PATH conjurePackageCrtDirectory)
    else()
        message(WARNING "packaging: no Visual C++ redistributable folder or no dumpbin was found; installed binaries "
                        "get no vcruntime140*.dll / msvcp140*.dll beside them and start only where the Microsoft "
                        "Visual C++ Redistributable is installed")
    endif()
endif()

# conjure_package_install_crt(<component> <installed binary>...)
# Adds the install step of <component> that copies the Visual C++ runtime DLLs the installed binaries (paths relative
# to the install prefix) import next to them.
function(conjure_package_install_crt component)
    if(NOT conjurePackageCrtDirectory)
        return()
    endif()
    set(installedBinaries "")
    foreach(binary IN LISTS ARGN)
        list(APPEND installedBinaries "\${conjureInstallRoot}/${binary}")
    endforeach()
    list(JOIN installedBinaries "*" installedBinaries)
    set(script "${PROJECT_SOURCE_DIR}/runtime/cmake/ConjureMsvcRuntimeImports.cmake")
    install(CODE "
        set(conjureInstallRoot \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        execute_process(
            COMMAND \"${CMAKE_COMMAND}\"
                \"-DCONJURE_CRT_BINARIES=${installedBinaries}\"
                \"-DCONJURE_CRT_DESTINATION=\${conjureInstallRoot}\"
                \"-DCONJURE_CRT_SOURCE_DIRECTORY=${conjurePackageCrtDirectory}\"
                \"-DCONJURE_CRT_DUMPBIN=${CONJURE_MSVC_DUMPBIN}\"
                -P \"${script}\"
            RESULT_VARIABLE conjureCrtResult)
        if(NOT conjureCrtResult EQUAL 0)
            message(FATAL_ERROR \"packaging: the Visual C++ runtime DLLs could not be placed beside the installed \"
                                \"binaries (${script} failed)\")
        endif()"
        COMPONENT ${component}
    )
endfunction()

# Use the same targets for install, runtime dependency inspection and debug symbols. build.package_tool
# compares this list with the engine's RUNTIME_COMPONENT_TABLE and the package layout check.
set(conjurePackageRuntimeComponents conjure_freetype)
set(conjurePackageBuiltComponents "")
foreach(library IN LISTS conjurePackageRuntimeComponents)
    if(TARGET ${library})
        list(APPEND conjurePackageBuiltComponents "${library}")
    endif()
endforeach()

# conjure_package_install_engine_files(<component>)
# What the editor and the player share: conjure_shared, the runtime components, nethost.dll, shaders/, the
# third-party notices and each component's notices.
function(conjure_package_install_engine_files component)
    install(TARGETS conjure_shared
        RUNTIME DESTINATION . COMPONENT ${component}
        LIBRARY DESTINATION . COMPONENT ${component}
        ARCHIVE DESTINATION lib COMPONENT sdk EXCLUDE_FROM_ALL
    )
    # Nothing links a runtime component, so its import library has no reader in a package.
    if(conjurePackageBuiltComponents)
        install(TARGETS ${conjurePackageBuiltComponents}
            RUNTIME DESTINATION . COMPONENT ${component}
            LIBRARY DESTINATION . COMPONENT ${component}
            ARCHIVE DESTINATION lib COMPONENT sdk EXCLUDE_FROM_ALL
        )
    endif()
    # The MSVC build links the nethost import library, so the executables load nethost.dll beside them
    # (engine/src/scripting/CMakeLists.txt); elsewhere nethost is linked statically.
    if(MSVC AND TARGET conjure_scripting_nethost)
        install(FILES "${conjurePackageBinDirectory}/nethost.dll" DESTINATION . COMPONENT ${component})
    endif()
    # Only what the renderer loads: the index and the blobs. The build's depfiles (*.d) beside them name the
    # build machine's source paths.
    if(TARGET conjure_shaders)
        install(DIRECTORY "${conjurePackageBinDirectory}/shaders/" DESTINATION shaders COMPONENT ${component}
            FILES_MATCHING PATTERN "index.json" PATTERN "*.dxil" PATTERN "*.spv")
    endif()
    if(conjurePackageNoticesFile)
        install(FILES "${conjurePackageNoticesFile}" DESTINATION . COMPONENT ${component})
    endif()
    # Export step 5 reads a component's notices beside the runtime notices and fails an export that ships the
    # component without them.
    if(conjurePackageComponentNoticesFiles)
        install(FILES ${conjurePackageComponentNoticesFiles} DESTINATION . COMPONENT ${component})
    endif()
endfunction()

# conjure_package_binaries(<out variable> <executable>...)
# The installed binaries whose Visual C++ runtime imports conjure_package_install_crt() reads: each <executable>, the
# shared library and the runtime components.
function(conjure_package_binaries outVariable)
    set(binaries "")
    foreach(executable IN LISTS ARGN)
        list(APPEND binaries "${executable}${CMAKE_EXECUTABLE_SUFFIX}")
    endforeach()
    list(APPEND binaries "${CMAKE_SHARED_LIBRARY_PREFIX}conjure_shared${CMAKE_SHARED_LIBRARY_SUFFIX}")
    foreach(library IN LISTS conjurePackageBuiltComponents)
        list(APPEND binaries "${CMAKE_SHARED_LIBRARY_PREFIX}${library}${CMAKE_SHARED_LIBRARY_SUFFIX}")
    endforeach()
    set(${outVariable} "${binaries}" PARENT_SCOPE)
endfunction()

#------------------------------------------------------------------------------
# player: the Distribution runtime an export copies into a game
#------------------------------------------------------------------------------
if(CMAKE_BUILD_TYPE STREQUAL "Distribution" AND TARGET conjure_runtime)
    install(TARGETS conjure_runtime RUNTIME DESTINATION . COMPONENT player)
    conjure_package_install_engine_files(player)
    conjure_package_binaries(conjurePackagePlayerBinaries conjure_runtime)
    conjure_package_install_crt(player ${conjurePackagePlayerBinaries})
endif()

#------------------------------------------------------------------------------
# editor: what a game maker installs
#------------------------------------------------------------------------------
if(NOT TARGET conjure_editor)
    return()
endif()

if(NOT CONJURE_TRIM_BUILD_PATHS)
    message(STATUS "packaging: CONJURE_TRIM_BUILD_PATHS is OFF, so the editor packages of this tree name its source "
                   "and build directories (tools/package_editor.py turns it on)")
endif()
# On Windows conjure_editor is the GUI program the shortcuts start and conjure_editor_cli its console twin for
# terminals and scripts (04_editor.md D29); both ship.
set(conjurePackageEditorTargets conjure_editor)
if(TARGET conjure_editor_cli)
    list(APPEND conjurePackageEditorTargets conjure_editor_cli)
endif()
install(TARGETS ${conjurePackageEditorTargets} RUNTIME DESTINATION . COMPONENT editor)
conjure_package_install_engine_files(editor)
if(TARGET conjure_thirdparty_editor_font_files)
    install(DIRECTORY "${conjurePackageBinDirectory}/fonts/" DESTINATION fonts COMPONENT editor)
endif()
# The engine content the editor mounts as engine://. A game never gets the folder: its export cooks what its content
# reaches into the packs.
if(TARGET conjure_thirdparty_engine_content_files)
    install(DIRECTORY "${conjurePackageBinDirectory}/engine/" DESTINATION engine COMPONENT editor)
endif()
# Both archives and the Windows installer take the same sources as the editor. No editor data under player/.
# Take them straight from the checkout so an old file in an incremental build cannot slip into a download.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/editor/starter/" DESTINATION starter COMPONENT editor
    PATTERN ".conjure" EXCLUDE
    PATTERN "bin" EXCLUDE
    PATTERN "obj" EXCLUDE
)
set(conjureExamples "${conjurePackageBinDirectory}/examples")
install(FILES "${conjureExamples}/catalogue.json" "${conjureExamples}/grid-sweeper.jxl"
    DESTINATION examples COMPONENT editor)
if(CONJURE_EXAMPLE_TAG STREQUAL "")
    install(FILES "${conjureExamples}/Conjure-grid-sweeper.pack" DESTINATION examples COMPONENT editor)
endif()
# managed/ comes from the folder the SDK's build target names (CONJURE_MANAGED_OUTPUT_DIR), never from a path written
# here. A tree whose binaries ship stops its configure when there is none (cmake/ConjurePackagingChecks.cmake).
set(conjurePackageHasManagedExport OFF)
set(conjurePackageManagedDirectory "")
if(TARGET conjure_managed_sdk_export)
    set(conjurePackageHasManagedExport ON)
    get_target_property(conjurePackageManagedDirectory conjure_managed_sdk_export CONJURE_MANAGED_OUTPUT_DIR)
endif()
conjure_package_managed_check(conjurePackageManagedProblem conjurePackageManagedFatal "${CONJURE_TRIM_BUILD_PATHS}"
    "${CONJURE_WITH_SCRIPTING}" "${conjurePackageHasManagedExport}" "${conjurePackageManagedDirectory}")
if(conjurePackageManagedFatal)
    message(FATAL_ERROR "packaging: the editor package would have no managed/, so the installed editor could neither "
                        "run nor export scripts: ${conjurePackageManagedProblem}")
elseif(NOT conjurePackageManagedProblem STREQUAL "")
    message(STATUS "packaging: the editor packages of this tree have no managed/: ${conjurePackageManagedProblem}")
elseif(conjurePackageHasManagedExport)
    install(DIRECTORY "${conjurePackageManagedDirectory}/" DESTINATION managed COMPONENT editor)
endif()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/NOTICE" DESTINATION . COMPONENT editor)
conjure_package_binaries(conjurePackageEditorBinaries ${conjurePackageEditorTargets})
conjure_package_install_crt(editor ${conjurePackageEditorBinaries})
set(conjurePackageEditorPdbs "")
foreach(conjurePackageEditorTarget IN LISTS conjurePackageEditorTargets ITEMS conjure_shared)
    list(APPEND conjurePackageEditorPdbs "$<TARGET_PDB_FILE:${conjurePackageEditorTarget}>")
endforeach()
foreach(library IN LISTS conjurePackageBuiltComponents)
    list(APPEND conjurePackageEditorPdbs "$<TARGET_PDB_FILE:${library}>")
endforeach()

if(MSVC)
    install(FILES ${conjurePackageEditorPdbs} DESTINATION . COMPONENT symbols EXCLUDE_FROM_ALL)
endif()

#------------------------------------------------------------------------------
# The packages (CPack)
#------------------------------------------------------------------------------
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|x64)$")
    set(conjurePackageArchitecture "x64")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64|arm64)$")
    set(conjurePackageArchitecture "arm64")
else()
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" conjurePackageArchitecture)
endif()
string(TOLOWER "${CMAKE_SYSTEM_NAME}" conjurePackagePlatform)

# The version the editor shows (CONJURE_VERSION_LABEL in the root CMakeLists.txt, build_info.h) names the packages.
set(conjurePackageVersion "${CONJURE_RELEASE_VERSION}")

set(CPACK_PACKAGE_NAME "Conjure")
set(CPACK_PACKAGE_VENDOR "the Conjure contributors")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Conjure, a game engine and its editor")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://docs.conjure-engine.com")
set(CPACK_PACKAGE_VERSION "${conjurePackageVersion}")
set(CPACK_PACKAGE_FILE_NAME "Conjure-${conjurePackageVersion}-${conjurePackagePlatform}-${conjurePackageArchitecture}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Conjure")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_CHECKSUM "SHA256")
# The values reach CPackConfig.cmake escaped, so a Windows path keeps its backslashes.
set(CPACK_VERBATIM_VARIABLES TRUE)
set(CPACK_OUTPUT_FILE_PREFIX "${PROJECT_BINARY_DIR}/packages")
# Only the editor component of this tree, and the player component of the Distribution tree under player/.
set(CPACK_INSTALL_CMAKE_PROJECTS "${PROJECT_BINARY_DIR};Conjure;editor;/")
if(CONJURE_PACKAGE_PLAYER_BUILD_DIR)
    if(NOT EXISTS "${CONJURE_PACKAGE_PLAYER_BUILD_DIR}/cmake_install.cmake")
        message(FATAL_ERROR "packaging: CONJURE_PACKAGE_PLAYER_BUILD_DIR '${CONJURE_PACKAGE_PLAYER_BUILD_DIR}' is "
                            "not a configured build directory")
    endif()
    list(APPEND CPACK_INSTALL_CMAKE_PROJECTS "${CONJURE_PACKAGE_PLAYER_BUILD_DIR};Conjure;player;/player")
else()
    message(STATUS "packaging: CONJURE_PACKAGE_PLAYER_BUILD_DIR is empty, so the packages carry no player/")
endif()

if(WIN32)
    set(CPACK_GENERATOR "ZIP")
    # makensis 3.03 or newer (CPack's requirement); the NSIS installer registers itself in HKLM.
    find_program(CONJURE_PACKAGE_MAKENSIS NAMES makensis
        PATHS "[HKEY_LOCAL_MACHINE\\SOFTWARE\\NSIS]" "[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\NSIS]"
        DOC "The NSIS compiler that builds the editor's installer (cmake/ConjurePackaging.cmake)")
    if(CONJURE_PACKAGE_MAKENSIS)
        list(APPEND CPACK_GENERATOR "NSIS")
    else()
        message(STATUS "packaging: NSIS was not found, so cpack builds the .zip only")
    endif()
    # The installer is built from this project's own template (cmake/packaging/NSIS.template.in), which CPack looks
    # for on its module path before its own.
    set(CPACK_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake/packaging" ${CMAKE_MODULE_PATH})
    set(CPACK_NSIS_PACKAGE_NAME "Conjure ${conjurePackageVersion}")
    set(CPACK_NSIS_DISPLAY_NAME "Conjure")
    set(CPACK_NSIS_URL_INFO_ABOUT "${CPACK_PACKAGE_HOMEPAGE_URL}")
    set(CPACK_NSIS_HELP_LINK "${CPACK_PACKAGE_HOMEPAGE_URL}")
    set(CPACK_NSIS_COMPRESSOR "/SOLID lzma")
    cmake_path(NATIVE_PATH PROJECT_SOURCE_DIR conjurePackageSourceDirectory)
    set(CPACK_NSIS_MUI_ICON "${conjurePackageSourceDirectory}\\editor\\resources\\conjure_editor.ico")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "conjure_editor.exe")
    set(CONJURE_PACKAGE_NSIS_FILE_NAME "${CPACK_PACKAGE_FILE_NAME}-setup")
    # The installer's own file name: CPack names it after CPACK_PACKAGE_FILE_NAME, the zip keeps that name.
    set(CPACK_PROJECT_CONFIG_FILE "${PROJECT_BINARY_DIR}/ConjurePackagingGenerators.cmake")
    file(CONFIGURE OUTPUT "${CPACK_PROJECT_CONFIG_FILE}" CONTENT [[
# Written by cmake/ConjurePackaging.cmake: per-generator settings CPack reads while it runs.
if(CPACK_GENERATOR STREQUAL "NSIS")
    set(CPACK_PACKAGE_FILE_NAME "@CONJURE_PACKAGE_NSIS_FILE_NAME@")
endif()
]] @ONLY)
else()
    set(CPACK_GENERATOR "TGZ")
    # The Linux binaries carry their debug information; the tarball ships them stripped (owner's answer 4: debug
    # symbols are a separate concern, revisited once the editor has a stable build).
    set(CPACK_STRIP_FILES TRUE)
endif()

include(CPack)
