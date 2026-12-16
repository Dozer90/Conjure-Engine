# The feature_test sample (docs/design/08_testing.md 7.2): a project of data and C# scripts, with no C++. Its scripts
# are built into the game assembly Game.dll by conjure_managed_feature_test_scripts, against the managed SDK of this
# tree. The CTest entries conjure_managed_sources_match.feature_test_scripts and
# conjure_managed_source_tree_clean.feature_test_scripts check that SOURCES names every .cs the project compiles and
# that no build wrote bin/ or obj/ beside it (cmake/ConjureManaged.cmake).
#
# The only result is CONJURE_FEATURE_TEST_MANAGED_DIR, the folder holding Game.dll. A tree without the SDK sets nothing,
# so a value left in the cache by an earlier configure may remain: read it only inside
# if(TARGET conjure_managed_feature_test_scripts). Consumers take the sample's own path from the source tree
# ($<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/samples/feature_test>), never from a variable of this file, so a
# tree configured without the samples still names it.

if(NOT TARGET conjure_managed_sdk)
    message(STATUS "samples/feature_test: no managed SDK in this tree (scripting or the managed build is off), "
        "Game.dll is not built")
    return()
endif()

conjure_add_managed_project(
    NAME feature_test_scripts
    PROJECT scripts/Game.csproj
    OUTPUT "${PROJECT_BINARY_DIR}/bin/samples/feature_test/managed"
    PROPERTIES "ConjureManagedDir=${CONJURE_MANAGED_SDK_DIR}"
    SOURCES
        scripts/AudioParams.cs
        scripts/CameraOrbit.cs
        scripts/CameraToggle.cs
        scripts/ChainWiggle.cs
        scripts/Churner.cs
        scripts/CoinSpawner.cs
        scripts/ComponentApi.cs
        scripts/DayCycle.cs
        scripts/DebugDrawProbe.cs
        scripts/DodSpanMover.cs
        scripts/EventBus.cs
        scripts/EventReceiver.cs
        scripts/EventSender.cs
        scripts/FeatureCheck.cs
        scripts/FeatureChecklist.cs
        scripts/FeatureScript.cs
        scripts/FieldZoo.cs
        scripts/FieldZooMode.cs
        scripts/ForceApplier.cs
        scripts/HotReloadProbe.cs
        scripts/InputProbe.cs
        scripts/LayerAsserter.cs
        scripts/LifecycleProbe.cs
        scripts/LogProbe.cs
        scripts/MustNotRun.cs
        scripts/OneShotTrigger.cs
        scripts/ParticleMotion.cs
        scripts/ParticleSpawner.cs
        scripts/PlatformMover.cs
        scripts/PlayerController.cs
        scripts/PluginCounter.cs
        scripts/PluginProbe.cs
        scripts/QueryApi.cs
        scripts/RaycastProbe.cs
        scripts/RenderingProbe.cs
        scripts/SceneLoader.cs
        scripts/Spinner.cs
        scripts/SpriteFlipper.cs
        scripts/SpriteGridSpawner.cs
        scripts/TimeProbe.cs
        scripts/TriggerLogger.cs
        scripts/UiProbe.cs
    DEPENDS conjure_managed_sdk
)

set(CONJURE_FEATURE_TEST_MANAGED_DIR "${CONJURE_MANAGED_FEATURE_TEST_SCRIPTS_OUTPUT_DIR}" CACHE INTERNAL
    "directory holding the feature_test sample's Game.dll (valid with the target conjure_managed_feature_test_scripts)")
