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
    PROJECT Game.csproj
    OUTPUT "${PROJECT_BINARY_DIR}/bin/samples/feature_test/managed"
    PROPERTIES "ConjureManagedDir=${CONJURE_MANAGED_SDK_DIR}"
    SOURCES
        assets/scripts/AudioParams.cs
        assets/scripts/CameraOrbit.cs
        assets/scripts/CameraToggle.cs
        assets/scripts/ChainWiggle.cs
        assets/scripts/Churner.cs
        assets/scripts/CoinSpawner.cs
        assets/scripts/ComponentApi.cs
        assets/scripts/DayCycle.cs
        assets/scripts/DebugDrawProbe.cs
        assets/scripts/DodSpanMover.cs
        assets/scripts/EventBus.cs
        assets/scripts/EventReceiver.cs
        assets/scripts/EventSender.cs
        assets/scripts/FeatureCheck.cs
        assets/scripts/FeatureChecklist.cs
        assets/scripts/FeatureScript.cs
        assets/scripts/FieldZoo.cs
        assets/scripts/FieldZooMode.cs
        assets/scripts/ForceApplier.cs
        assets/scripts/HotReloadProbe.cs
        assets/scripts/InputProbe.cs
        assets/scripts/LayerAsserter.cs
        assets/scripts/LifecycleProbe.cs
        assets/scripts/LogProbe.cs
        assets/scripts/MustNotRun.cs
        assets/scripts/OneShotTrigger.cs
        assets/scripts/ParticleMotion.cs
        assets/scripts/ParticleSpawner.cs
        assets/scripts/PlatformMover.cs
        assets/scripts/PlatformRide.cs
        assets/scripts/PlayerController.cs
        assets/scripts/PluginCounter.cs
        assets/scripts/PluginProbe.cs
        assets/scripts/QueryApi.cs
        assets/scripts/RaycastProbe.cs
        assets/scripts/RenderingProbe.cs
        assets/scripts/SceneLoader.cs
        assets/scripts/Spinner.cs
        assets/scripts/SpriteFlipper.cs
        assets/scripts/SpriteGridSpawner.cs
        assets/scripts/TimeProbe.cs
        assets/scripts/TriggerLogger.cs
        assets/scripts/UiProbe.cs
    DEPENDS conjure_managed_sdk
)

set(CONJURE_FEATURE_TEST_MANAGED_DIR "${CONJURE_MANAGED_FEATURE_TEST_SCRIPTS_OUTPUT_DIR}" CACHE INTERNAL
    "directory holding the feature_test sample's Game.dll (valid with the target conjure_managed_feature_test_scripts)")
