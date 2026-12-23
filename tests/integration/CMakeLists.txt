# Integration tests (docs/design/08_testing.md 6.1, ARCHITECTURE.md 11 "Wave 3 exit" and "Wave 4 exit"): the
# cross-module scenarios, one file per scenario, one or two cases per file. Everything is headless: the null
# window, the null rhi device, the null audio backend, the null script host unless a [scripting] case starts
# the real CLR, memory file systems and temp directories.
#
# Wave 3 (no engine module needed):
#   test_assets_renderer_headless.cpp   a generated glTF through assets into the renderer on the null device
#   test_scripting_scene.cpp            null_script_host + scene: scripts survive save / load and prefabs (R29)
#   test_assets_scene.cpp               a .scene.json imported through the database binds asset_ref fields (R25)
#
# Wave 4 (engine::application through conjure::testing::headless_engine, ENGINE):
#   test_headless_frames.cpp            600 frames: fixed updates, rhi submissions, no ERROR
#   test_scene_roundtrip.cpp            tests/assets/scenes/roundtrip.scene.json byte-identical; hash after load
#   test_hierarchy_propagation.cpp      depth-8 chain, 10,000-entity frame allocation-free
#   test_physics_stack.cpp              ten boxes settle and sleep
#   test_prefab_spawn_destroy.cpp       tests/assets/prefabs/crate.prefab.json spawned and destroyed per frame
#   test_scene_switch.cpp               additive load, unload, reload
#   test_determinism.cpp                hash sequences at 0, 2 and 8 workers (R41)
#   test_script_lifecycle.cpp           [scripting] LifecycleProbe over the real CLR
#   test_hot_reload.cpp                 [scripting] variant B reload: fields kept, removed class disabled
#   test_ai_protocol_e2e.cpp            the Grid Sweeper command file through editor::headless_runner (R15)
#   test_ui_acceptance.cpp              the game UI's acceptance criteria (19_ui_system.md 2.1) on
#                                       tests/assets/projects/ui_hud; one [dotnet][slow] case builds its scripts
#   test_engine_physics_interpolation.cpp, test_engine_project_boot.cpp, test_engine_render_failure.cpp
#                                       the engine scenarios of 06_engine_loop.md 10
#
# Wave 5:
#   test_stress_sample.cpp              [slow] samples/stress_test's command file replayed in process through
#                                       conjure::test_support_engine (stress_sample.h); its 10,000 dynamic boxes
#                                       boot headless and settle in 120 frames (no timing)
#
# conjure_integration_plugin_tests (LINK_ENGINE_SHARED) holds test_module_plugin.cpp alone: it loads the
# fixture plugin fixtures/sample_plugin, which links conjure_shared, so the host must share that one engine copy
# (07_modules.md D1). The static executable keeps meaningful memory_guard and allocation_scope checks for the
# other scenarios, which a LINK_ENGINE_SHARED executable cannot count (cmake/ConjureTesting.cmake).

if(NOT TARGET conjure::scene OR NOT TARGET conjure::renderer)
    message(STATUS "integration: scene and renderer are required, integration tests skipped")
    return()
endif()

#------------------------------------------------------------------------------
# Wave 3 scenarios and the engine scenarios in one executable
#------------------------------------------------------------------------------
# Only the scripting scenarios need conjure::scripting. The sanitizer presets configure with
# CONJURE_WITH_SCRIPTING=OFF (08_testing.md D13) and must still run the other scenarios under label integration.
set(integrationSources
    integration_test_support.cpp
    integration_test_support.h
    test_assets_renderer_headless.cpp
    test_assets_scene.cpp
)
set(integrationDeps
    conjure::assets
    conjure::ecs
    conjure::renderer
    conjure::rhi
    conjure::scene
)
set(integrationOptions "")
if(TARGET conjure::scripting)
    list(APPEND integrationSources test_scripting_scene.cpp)
    list(APPEND integrationDeps conjure::scripting)
else()
    message(STATUS "integration: conjure::scripting is not available, the scripting scenarios are omitted")
endif()

set(integrationHasEngine FALSE)
if(TARGET conjure::test_support_engine)
    set(integrationHasEngine TRUE)
    set(integrationOptions ENGINE)
    list(APPEND integrationSources
        integration_engine_support.cpp
        integration_engine_support.h
        test_determinism.cpp
        test_engine_project_boot.cpp
        test_engine_render_failure.cpp
        test_headless_frames.cpp
        test_hierarchy_propagation.cpp
        test_prefab_spawn_destroy.cpp
        test_scene_roundtrip.cpp
        test_scene_switch.cpp
        test_ui_acceptance.cpp
    )
    list(APPEND integrationDeps conjure::engine conjure::modules conjure::platform)
    if(TARGET conjure::physics)
        list(APPEND integrationSources test_engine_physics_interpolation.cpp test_physics_stack.cpp)
        list(APPEND integrationDeps conjure::physics)
    endif()
    if(TARGET conjure::scripting)
        list(APPEND integrationSources test_hot_reload.cpp test_script_lifecycle.cpp)
    endif()
    if(TARGET conjure::editor_core)
        list(APPEND integrationSources test_ai_protocol_e2e.cpp)
        list(APPEND integrationDeps conjure::editor_core)
    endif()
    # The stress case boots the saved scene with physics and the renderer on (REQUIRE(engine.renderer_enabled())). The
    # directory already needs conjure::renderer; the guard names it too so the case keeps its own requirement.
    set(integrationHasStressSample FALSE)
    if(TARGET conjure::editor_core AND TARGET conjure::physics AND TARGET conjure::renderer)
        set(integrationHasStressSample TRUE)
        list(APPEND integrationSources test_stress_sample.cpp)
    endif()
else()
    message(STATUS "integration: conjure::test_support_engine is not available, the engine scenarios are omitted")
endif()

conjure_add_test_module(integration
    ${integrationOptions}
    SOURCES
        ${integrationSources}
    DEPS
        ${integrationDeps}
    LABELS integration
    TIMEOUT 600
)

# The renderer reads the index conjure_shaders built (the same arrangement as tests/renderer).
add_dependencies(conjure_integration_tests conjure_shaders)
get_target_property(integrationShaderDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
target_compile_definitions(conjure_integration_tests PRIVATE
    CONJURE_TEST_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${integrationShaderDir}>"
)

if(integrationHasEngine)
    # CoreCLR outlives the case that starts it. Its own Linux operator new calls can otherwise
    # debit a later case when a runtime worker frees the blocks (#378).
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET conjure::scripting)
        target_compile_definitions(conjure_integration_tests PRIVATE CONJURE_TEST_RUNTIME_LIBRARY="libcoreclr.so")
    endif()

    # The [scripting] scenarios load the v1 and v2 builds of Conjure.TestScripts.
    if(TARGET conjure_managed_test_scripts_v2 AND CONJURE_MANAGED_TEST_SCRIPTS_DIR)
        add_dependencies(conjure_integration_tests conjure_managed_test_scripts_v2)
        target_compile_definitions(conjure_integration_tests PRIVATE
            CONJURE_INTEGRATION_TEST_SCRIPTS_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_TEST_SCRIPTS_DIR}>"
        )
    endif()
    # test_ui_acceptance.cpp reads the interpreter's capability table (engine/src/ui/capability_table.h). Its
    # [dotnet][slow] case builds the ui_hud fixture's scripts with the real dotnet against the managed SDK this tree
    # builds, from the source root so that global.json chooses the SDK; it is compiled only where the build has the
    # scripting module and the SDK, so no build registers an entry that could only skip.
    target_include_directories(conjure_integration_tests PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")
    if(TARGET conjure::scripting AND TARGET conjure_managed_sdk)
        # The managed build resolved dotnet (cmake/ConjureManaged.cmake, included by the root CMakeLists.txt).
        add_dependencies(conjure_integration_tests conjure_managed_sdk)
        target_compile_definitions(conjure_integration_tests PRIVATE
            CONJURE_INTEGRATION_TEST_HAS_DOTNET=1
            CONJURE_INTEGRATION_TEST_DOTNET="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_DOTNET_EXECUTABLE}>"
            CONJURE_INTEGRATION_MANAGED_SDK_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_MANAGED_SDK_DIR}>"
            CONJURE_INTEGRATION_SOURCE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}>"
        )
    else()
        target_compile_definitions(conjure_integration_tests PRIVATE CONJURE_INTEGRATION_TEST_HAS_DOTNET=0)
    endif()
    # The AI protocol scenario runs the editor owner's Grid Sweeper command file (08_testing.md 6.1).
    target_compile_definitions(conjure_integration_tests PRIVATE
        CONJURE_INTEGRATION_EDITOR_COMMAND_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/tests/editor/data/commands>"
    )
    # The stress sample scenario stages samples/stress_test and replays its command file through
    # testing::replay_stress_sample (stress_sample.h, conjure::test_support_engine).
    if(integrationHasStressSample)
        set(stressSampleDir "${PROJECT_SOURCE_DIR}/samples/stress_test")
        target_compile_definitions(conjure_integration_tests PRIVATE
            CONJURE_INTEGRATION_STRESS_SAMPLE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${stressSampleDir}>"
        )
    endif()
endif()

# A case whose name carries the [slow] tag takes longer than a second (CONVENTIONS.md 6): it gets the label slow, so
# the default test presets (which exclude "slow") leave it out and the nightly presets run it. doctest's discovery
# already registered every case; this side file, like tests/editor's, runs after the module's label file and adds
# the label to the cases whose name carries the tag. A [dotnet][slow] case builds C# with the real dotnet and gets the
# labels dotnet and slow and 660 s instead of the module's 600: its doctest timeout (600 s) and a minute more, so a
# hung build fails the case naming it before CTest kills the process.
set(integrationTagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_integration_tests_tag_labels.cmake")
file(WRITE "${integrationTagLabelsFile}"
    "if(DEFINED conjure_integration_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_integration_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[dotnet\\\\]\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;integration;dotnet;slow\" TIMEOUT 660)\n"
    "        elseif(entry MATCHES \"\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;integration;slow\")\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${integrationTagLabelsFile}")

#------------------------------------------------------------------------------
# The plugin scenario: the fixture module and its LINK_ENGINE_SHARED host
#------------------------------------------------------------------------------
if(integrationHasEngine AND TARGET conjure::shared AND TARGET conjure::test_support_engine_shared)
    set(CONJURE_INTEGRATION_MODULE_DIR "${PROJECT_BINARY_DIR}/test_modules_integration" CACHE INTERNAL
        "Where the build places the integration fixture modules; tests/downloaded reads it as well"
    )
    set(pluginSourceDir "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sample_plugin")
    configure_file(
        "${pluginSourceDir}/module.json"
        "${CONJURE_INTEGRATION_MODULE_DIR}/sample_plugin/module.json"
        COPYONLY
    )
    conjure_add_game_module(conjure_integration_sample_plugin
        MANIFEST "${pluginSourceDir}/module.json"
        OUTPUT_ROOT "${CONJURE_INTEGRATION_MODULE_DIR}/sample_plugin"
        SOURCES "${pluginSourceDir}/sample_plugin.cpp"
    )
    set_target_properties(conjure_integration_sample_plugin PROPERTIES FOLDER "Tests/ModuleFixtures")

    conjure_add_test_module(integration_plugin
        ENGINE
        LINK_ENGINE_SHARED
        SOURCES
            integration_engine_support.cpp
            integration_engine_support.h
            test_module_plugin.cpp
        LABELS integration
        TIMEOUT 300
    )
    add_dependencies(conjure_integration_plugin_tests conjure_integration_sample_plugin)
    target_compile_definitions(conjure_integration_plugin_tests PRIVATE
        CONJURE_INTEGRATION_MODULE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_INTEGRATION_MODULE_DIR}>"
    )

    # The posting plugin of the issue #354 cases gets a module root of its own: a project loads every module its
    # search path holds, and the projects that search the root above expect the sample plugin alone.
    set(postingModuleDir "${PROJECT_BINARY_DIR}/test_modules_integration_posting")
    set(postingSourceDir "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/posting_plugin")
    configure_file(
        "${postingSourceDir}/module.json"
        "${postingModuleDir}/posting_plugin/module.json"
        COPYONLY
    )
    conjure_add_game_module(conjure_integration_posting_plugin
        MANIFEST "${postingSourceDir}/module.json"
        OUTPUT_ROOT "${postingModuleDir}/posting_plugin"
        SOURCES "${postingSourceDir}/posting_plugin.cpp"
    )
    set_target_properties(conjure_integration_posting_plugin PROPERTIES FOLDER "Tests/ModuleFixtures")
    add_dependencies(conjure_integration_plugin_tests conjure_integration_posting_plugin)
    target_compile_definitions(conjure_integration_plugin_tests PRIVATE
        CONJURE_INTEGRATION_POSTING_MODULE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${postingModuleDir}>"
    )

    # The failing-entry plugin of the same cases, under a third root: no project searches it, a test adds its
    # manifest to a running session.
    set(failingModuleDir "${PROJECT_BINARY_DIR}/test_modules_integration_failing")
    set(failingSourceDir "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/failing_entry_plugin")
    configure_file(
        "${failingSourceDir}/module.json"
        "${failingModuleDir}/failing_entry_plugin/module.json"
        COPYONLY
    )
    conjure_add_game_module(conjure_integration_failing_entry_plugin
        MANIFEST "${failingSourceDir}/module.json"
        OUTPUT_ROOT "${failingModuleDir}/failing_entry_plugin"
        SOURCES "${failingSourceDir}/failing_entry_plugin.cpp"
    )
    set_target_properties(conjure_integration_failing_entry_plugin PROPERTIES FOLDER "Tests/ModuleFixtures")
    add_dependencies(conjure_integration_plugin_tests conjure_integration_failing_entry_plugin)
    target_compile_definitions(conjure_integration_plugin_tests PRIVATE
        CONJURE_INTEGRATION_FAILING_MODULE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${failingModuleDir}>"
    )

    # The subsystem plugin of the code sweep F073 cases, built twice from one source: one module hands the engine a
    # subsystem from its entry, the other from its onActivated. Each has a root of its own, so that a project loads
    # one of them and a test adds the other's manifest to a running session.
    set(subsystemSourceDir "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/subsystem_plugin")
    foreach(variant IN ITEMS entry activated)
        set(subsystemModuleDir "${PROJECT_BINARY_DIR}/test_modules_integration_subsystem_${variant}")
        configure_file(
            "${subsystemSourceDir}/${variant}/module.json"
            "${subsystemModuleDir}/subsystem_${variant}_plugin/module.json"
            COPYONLY
        )
        set(subsystemDefines "")
        if(variant STREQUAL "activated")
            set(subsystemDefines SUBSYSTEM_PLUGIN_FROM_ACTIVATED)
        endif()
        conjure_add_game_module(conjure_integration_subsystem_${variant}_plugin
            MANIFEST "${subsystemSourceDir}/${variant}/module.json"
            OUTPUT_ROOT "${subsystemModuleDir}/subsystem_${variant}_plugin"
            SOURCES "${subsystemSourceDir}/subsystem_plugin.cpp"
            DEFINES ${subsystemDefines}
        )
        set_target_properties(conjure_integration_subsystem_${variant}_plugin PROPERTIES
            FOLDER "Tests/ModuleFixtures"
        )
        add_dependencies(conjure_integration_plugin_tests conjure_integration_subsystem_${variant}_plugin)
        string(TOUPPER "${variant}" upper)
        target_compile_definitions(conjure_integration_plugin_tests PRIVATE
            CONJURE_INTEGRATION_SUBSYSTEM_${upper}_MODULE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${subsystemModuleDir}>"
        )
    endforeach()
endif()
