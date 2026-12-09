# Downloaded-asset tests (docs/design/08_testing.md 6.1, D12): conjure_downloaded_tests, label downloaded. Every case
# needs the public assets tools/download_test_assets.py fetches into tests/.downloaded, starts with
# CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS) (exit 77 without tests/.assets_ready) and carries [downloaded]
# in its name. The test presets leave the label out, so a fresh clone without network stays green; run them with
# ctest -L downloaded --no-tests=error.
#
#   test_gltf_damaged_helmet.cpp   Khronos DamagedHelmet through the glTF importer and the asset database of a
#                                  temporary project, uploaded by the renderer on the null device
#   test_hdri_import.cpp           the 1k kloofendal HDRI through the environment importer and its bake, uploaded by
#                                  the renderer on the null device
#   test_feature_test_replay.cpp   samples/feature_test/commands/build_feature_test.json replayed by a headless editor
#                                  over the staged sample: the written scenes and prefabs equal the committed ones
#   test_feature_test_scene.cpp    the staged sample with its Game.dll on the real CLR for 600 frames: every component
#                                  type present, every native entry called unless tests/binding_exclusions.json
#                                  lists it, every script check passed (a missing .NET runtime or Game.dll fails)
#   test_export_roundtrip.cpp      the staged sample (no Game.dll, no plugin) exported through engine::export_pipeline;
#                                  the exported conjure_runtime boots it headless for 60 frames and exits 0, and the
#                                  exported folder loads into the same component counts as the development project
#
# The executable links conjure_shared (LINK_ENGINE_SHARED) because the replay and the scene run of the feature_test
# sample load its sample_plugin, which links conjure_shared too (07_modules.md D1): the process must hold one engine
# copy. DEPS therefore names no engine library: conjure_add_test_module already links conjure::shared and
# conjure::test_support_engine_shared, and editor_core, scripting, renderer and physics are inside conjure_shared, so a
# static one here would be a second engine (two component registries, two binding counter tables). The trade-off is
# the one conjure_integration_plugin_tests makes: a LINK_ENGINE_SHARED executable keeps the C runtime's allocation
# functions, so memory_guard and allocation_scope count nothing here (cmake/ConjureTesting.cmake): these scenarios
# have no leak gate and turn the headless_engine memory check off.

if(NOT TARGET conjure::shared OR NOT TARGET conjure::test_support_engine_shared)
    message(STATUS
        "downloaded: conjure::shared and conjure::test_support_engine_shared are required, downloaded tests skipped")
    return()
endif()

# The target checks only choose which scenarios compile.
set(downloadedSources "")
if(TARGET conjure::renderer)
    list(APPEND downloadedSources
        test_gltf_damaged_helmet.cpp
        test_hdri_import.cpp
    )
else()
    message(STATUS "downloaded: conjure::renderer is not available, the import scenarios are omitted")
endif()
# The two feature_test scenarios are guarded only on what their sources need to compile (the plugin folder is a
# compile definition below). A tree that has those but not the renderer, physics or audio the sample uses builds them
# and fails them at run time: the replay on the components it cannot set, the scene run on its renderer REQUIRE, its
# component type lists and the script checks.
# The replay drives the editor (editor_core), writes script components (scripting) and stages the sample plugin.
if(TARGET conjure::editor_core AND TARGET conjure::scripting AND TARGET conjure_integration_sample_plugin)
    list(APPEND downloadedSources test_feature_test_replay.cpp)
else()
    message(STATUS
        "downloaded: editor_core, scripting or the sample plugin is not available, the feature_test replay is omitted")
endif()

# The scene run needs the sample's Game.dll (the managed target), the scripting bindings and the sample plugin.
if(TARGET conjure::scripting AND TARGET conjure::bindings AND TARGET conjure_managed_feature_test_scripts
        AND TARGET conjure_integration_sample_plugin)
    list(APPEND downloadedSources test_feature_test_scene.cpp)
else()
    message(STATUS
        "downloaded: scripting, the bindings, the sample's Game.dll or the sample plugin is not available, "
        "the feature_test scene run is omitted")
endif()

# The export round trip, the third scenario on the feature_test sample, is guarded only on conjure_runtime: it spawns
# the built runtime (its helper and paths are added below) and loads the sample with the renderer, physics, audio and
# scripting off, so it needs none of them.
if(TARGET conjure_runtime)
    list(APPEND downloadedSources test_export_roundtrip.cpp)
else()
    message(STATUS "downloaded: conjure_runtime is not available, the export round trip is omitted")
endif()

if(NOT downloadedSources)
    message(STATUS "downloaded: no scenario compiles in this configuration, conjure_downloaded_tests skipped")
    return()
endif()

conjure_add_test_module(downloaded
    ENGINE
    LINK_ENGINE_SHARED
    SOURCES
        ${downloadedSources}
    LABELS downloaded
    TIMEOUT 900
)

# A case whose name carries the [slow] tag (the export round trip and the two import scenarios) takes longer than a
# second (CONVENTIONS.md 6): it gets the label slow besides downloaded, as tests/integration's and tests/editor's side
# files give it, so ctest -L slow lists it with the other slow cases. Keeping downloaded is deliberate: pull-request
# CI's label step selects -L "downloaded|process", a regular expression, so these cases still run there beside the
# other downloaded scenarios, and the nightly presets run them as before; the test presets leave out both labels. No
# CI run gains or loses a case through this label. doctest's discovery already registered every case; this
# side file runs after the module's label file.
set(downloadedTagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_downloaded_tests_tag_labels.cmake")
file(WRITE "${downloadedTagLabelsFile}"
    "if(DEFINED conjure_downloaded_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_downloaded_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;downloaded;slow\")\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${downloadedTagLabelsFile}")

# The sample is named from the source tree, never from a variable samples/feature_test sets: a tree configured
# without the samples (or with an earlier value left in the cache) still names the right folder.
target_compile_definitions(conjure_downloaded_tests PRIVATE
    CONJURE_DOWNLOADED_FEATURE_TEST_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/samples/feature_test>"
)

# The binding coverage exclusions the scene run applies (docs/design/15_bindings.md 10).
set(downloadedExclusionsFile "${PROJECT_SOURCE_DIR}/tests/binding_exclusions.json")
target_compile_definitions(conjure_downloaded_tests PRIVATE
    CONJURE_DOWNLOADED_BINDING_EXCLUSIONS_FILE="$<PATH:CMAKE_PATH,NORMALIZE,${downloadedExclusionsFile}>"
)

# The sample's game assembly, where this tree builds it.
if(TARGET conjure_managed_feature_test_scripts)
    add_dependencies(conjure_downloaded_tests conjure_managed_feature_test_scripts)
    target_compile_definitions(conjure_downloaded_tests PRIVATE
        CONJURE_DOWNLOADED_FEATURE_TEST_MANAGED_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_FEATURE_TEST_MANAGED_DIR}>"
    )
endif()

# The fixture plugin tests/integration builds (its folder is a cache entry, so it is visible here).
if(TARGET conjure_integration_sample_plugin)
    add_dependencies(conjure_downloaded_tests conjure_integration_sample_plugin)
    target_compile_definitions(conjure_downloaded_tests PRIVATE
        CONJURE_DOWNLOADED_PLUGIN_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${CONJURE_INTEGRATION_MODULE_DIR}/sample_plugin>"
    )
endif()

# The renderer reads the index conjure_shaders built (the same arrangement as tests/integration).
if(TARGET conjure_shaders)
    add_dependencies(conjure_downloaded_tests conjure_shaders)
    get_target_property(downloadedShaderDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
    target_compile_definitions(conjure_downloaded_tests PRIVATE
        CONJURE_TEST_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${downloadedShaderDir}>"
    )
endif()

# The export round trip reads the runtime's paths through tests/integration's helper instead of a copy of it (the
# plugin executable there compiles it under LINK_ENGINE_SHARED as well), with the names that helper reads.
if(TARGET conjure_runtime)
    target_sources(conjure_downloaded_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/integration/integration_engine_support.cpp"
        "${PROJECT_SOURCE_DIR}/tests/integration/integration_engine_support.h"
    )
    target_include_directories(conjure_downloaded_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/integration")
    add_dependencies(conjure_downloaded_tests conjure_runtime)
    target_compile_definitions(conjure_downloaded_tests PRIVATE
        CONJURE_INTEGRATION_RUNTIME_EXECUTABLE="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE:conjure_runtime>>"
        CONJURE_INTEGRATION_RUNTIME_BIN_DIR="$<PATH:CMAKE_PATH,NORMALIZE,$<TARGET_FILE_DIR:conjure_runtime>>"
    )
endif()
